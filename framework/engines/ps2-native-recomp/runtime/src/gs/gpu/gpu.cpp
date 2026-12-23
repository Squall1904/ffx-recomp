#include "gpu.hpp"
#include "hwdraw.hpp"
#include "overlay.hpp"
#include "setup.hpp"
#include "tiles.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <webgpu/webgpu.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <filesystem>
#include <functional>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#ifdef __linux__
#include <pthread.h>
#endif

#include "trusted.hpp"
#define XXH_STATIC_LINKING_ONLY 1
#define XXH_INLINE_ALL 1
#include "smaa_area_tex.h"    // SMAA's tables (github.com/iryoku/smaa, MIT licence)
#include "smaa_search_tex.h"
#include "xxhash.h"  // xxHash 0.8.2 (BSD 2-clause, Yann Collet): XXH3-64, the hash PCSX2 names its texture replacements by
#include "hwcache.hpp"
#include "hwstat.hpp"

extern const char kGsShader[];
extern const char kBlitShader[];

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
}

namespace ps2::gs::gpu {

namespace {

enum Pipeline { kUpload, kCopyRead, kCopyWrite, kLoadClut, kDisplay, kRaster, kResolve, kSnapshot, kDecode, kPipelines };
const char *const kEntryPoints[kPipelines] = {"upload", "copy_read", "copy_write", "load_clut", "display", "raster", "resolve", "snapshot", "decode"};

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kClutSlots = 2048;
constexpr std::uint32_t kClutEntries = 512;
constexpr std::uint32_t kPrimWords = 28;
static_assert(kPrimWords == tiles::kPrimWords, "the tile lists (tiles.cpp) read the shape records");
// word 1 of a shape: its kind (0 triangle, 1 sprite, 2 line, 3 point) in the low byte, kUpscaledSource when its texture is an
// upscaled picture the GS drew, and kRenderedSource when a point-sampled sprite reads memory that an upload did not write last
// (gs.wgsl reads all three)
constexpr std::uint32_t kKindMask = 0xFFu, kUpscaledSource = 0x100u, kRenderedSource = 0x200u, kSelfShift = 0x400u;
static_assert(kKindMask == tiles::kKindMask, "the tile lists (tiles.cpp) read the shape records");
constexpr std::uint32_t kSetupWords = 40;  // 25 fields, then the texture, frame and depth formats as the shader needs them (fmt_words)
constexpr std::uint32_t kMipWords = 8;     // the mipmap words of a setup, in a table beside the setups (Batch::mips, make_mip)
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kDecodedOverrideWords = 28u << 20;  // the least override space (allocated in g_decoded only when overrides are on)
// The override space for HD texture packs: as much as the device lets one storage binding hold, up to 240 Mi words (960 MB; a 4x picture of a
// 256 x 256 texture is 1 Mi words, and a scene of Final Fantasy X draws about 180 textures). The offsets stay under 2^28 words (gs.wgsl).
std::uint32_t g_override_words = kDecodedOverrideWords;
std::uint64_t g_max_binding_bytes = 0;  // the device's maxStorageBufferBindingSize
constexpr std::uint32_t kDecodePrims = 64;
constexpr double kWideTaps = 1 << 20;  // texture reads (pixels of the boxes x taps x samples) from which a small batch decodes too (plan_decodes)


Mode g_mode = Mode::off;
bool g_live = false;  // PS2_GPU_HW=1 (experimental, off by default; see the top of hwdraw.cpp): the plain shapes go through the card path
std::uint64_t g_dispatches[kPipelines] = {}, g_submits = 0;
std::uint64_t g_trimmed_shapes = 0;  // shapes whose setup went without its mipmap words (mip_unused): they read level 0 with MMAG's filter anyway
std::uint64_t g_mip_setups = 0, g_mip_shapes = 0, g_filter_setups = 0, g_filter_shapes = 0;  // the mipmaps line of stats(): setups and shapes that read levels above 0 / only pick the filter per pixel

WGPUInstance g_instance = nullptr;
WGPUAdapter g_adapter = nullptr;
WGPUSurface g_surface = nullptr;
WGPUTextureFormat g_surface_format = WGPUTextureFormat_Undefined;
WGPUPresentMode g_present_mode = WGPUPresentMode_Fifo;
std::uint32_t g_frame_latency = 0;  // pictures the swap chain may keep in flight; 0 = the library's default (2)
std::uint32_t g_surface_width = 0, g_surface_height = 0;
WGPURenderPipeline g_blit = nullptr;
// PS2_BLIT_CHECK=<file>: a second present pass from that WGSL file (the blit to compare with, e.g. blit.wgsl before a change), drawn
// with g_blit into two textures of the window's size after every timed present of a PS2_GPU_PROFILE window run; the bytes are compared
// and a line "[blit-check]" says how many window pixels differ (a measuring aid for changes to blit.wgsl: they must give the same pixels)
WGPURenderPipeline g_blit_ref = nullptr;
WGPUBindGroupLayout g_blit_layout = nullptr;
WGPUBindGroup g_blit_group = nullptr;
WGPUBuffer g_blit_params = nullptr;
// SMAA (option bit 4): its parameters (blit.wgsl's Smaa), written with the blit's (words 8 to 15 of post::g_blit; word 15 says SMAA runs)
WGPUBuffer g_smaa_params = nullptr;
std::uint32_t g_last_raw[8] = {};  // the last picture's blit words as present() made them, before SMAA (present_again)
DisplaySource g_last_src = {};
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every backend and in the browser build).
struct Overlay {
    WGPURenderPipeline pipeline = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBindGroup group = nullptr;
    WGPUBuffer pixels = nullptr, rect = nullptr;
    std::uint64_t capacity = 0;  // bytes of `pixels`
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool on = false;
} g_overlay;
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
std::uint32_t g_picture_epoch = 0;  // counts what changes the picture without the game drawing: the quick menu's panel, a loaded state, a new swap chain
bool g_have_previous = false;
// the largest inner resolution: 4x was the most before; 6x and 8x render more samples than a 4K screen has, and the reduction to the
// window averages them (supersampling: steadier edges in motion)
constexpr std::uint32_t kMaxScale = 8;   // (the quick menu and keys.ini stop at 6x: 8x stuttered on the battle's shattering screen; 8 stays for PS2_SCALE_AT)
std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;
std::uint32_t g_sharp_2d = 1;
bool g_scale_edges = true;  // PS2_SCALE_EDGES=0: upscaled 2D pieces drawn as triangles may read past their texels (EDGE_CLAMP in gs.wgsl)

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & 1u) * g_field_words; }

bool g_timestamps = false;
bool g_subgroups = false;  // the device has subgroup operations: gs.wgsl uni() is subgroupBroadcastFirst (with_subgroups); PS2_GPU_SUBGROUPS=0 turns it off
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
std::uint32_t g_device_id = 0;  // and its device id (the video memory line, window.cpp, finds the same card by them)
std::string g_adapter_name;     // its name (gpu_profile.txt, window.cpp)
// The graphics chip's time ([speed] lines, the Auto that learns): every submit's pass and present are timed, in batches of kTsBatch
// submits read back together (kTsBatches of them in turn, so one can be read while the next fills). A submit that finds no free batch
// is not timed and counts at the average of the timed ones. (2026-12-20: before, one submit in two was timed and stood for both; it was
// always the same small one, so the line said 0.6 ms a picture on the 4090 where 3-5 were spent, and "not measured" most of the time.)
constexpr std::uint32_t kTsBatch = 16, kTsBatches = 4, kTsSlotQueries = 4;   // a submit's slot: pass start, pass end, present start, present end
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr;            // kTsBatch * kTsBatches slots, 256 bytes apart (the resolve alignment)
WGPUBuffer g_query_read[kTsBatches] = {};        // a batch's slots, 32 bytes each, mapped together
std::atomic<int> g_ts_state[kTsBatches];         // 0 free, 1 filling, 2 mapping, 3 ready to read
std::uint32_t g_ts_fill[kTsBatches] = {};        // slots written in the batch
std::uint32_t g_ts_batch = 0;                    // the batch being filled
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0, g_busy_est_ns = 0;
double g_ts_ns_per_tick = 1.0;                   // the timestamps' unit (wgpuQueueGetTimestampPeriod)
WGPUDevice g_device = nullptr;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr, g_readback = nullptr, g_decoded = nullptr;
std::uint32_t g_decoded_used = 0;
bool g_rendered[512] = {};
// Pages whose last writer was an upload from the processor (any format, 24-bit colour included), not a draw or a local copy: a large
// true-colour sprite drawn one texel to one pixel from such memory is a picture the game keeps at the console's size (gs.wgsl, "photo").
bool g_uploaded[512] = {};
// The page's high bytes (bits 24 to 31 of its words) are as uploaded, the same in all samples: only formats that write them (32 and 16
// bits) change them, draws in 24 bits (CT24, Z24) leave them. Final Fantasy X keeps textures (PSMT8H) in the high bytes of its Z buffer:
// read as an upscaled picture the GS drew (kUpscaledSource), they came out in blocks of the console's texels (Kilika's sky and mountains).
bool g_high_flat[512] = {};
// The frame (ps2::frames_run) of the last upload into each page: a page of the shown picture uploaded in the last few frames is a picture
// the processor makes itself (Final Fantasy X's films are 16 x 16 blocks put straight into the frame buffer), smoothed when it is shown
// upscaled (display_params, gs.wgsl display_smooth). PS2_SMOOTH_UPLOADS=0 turns that off.
std::uint64_t g_upload_frame[512] = {};
std::atomic<std::uint64_t> g_seen_frame{0};  // vblank_seen: the frame of the last vblank this side has reached
bool g_decode = true;
std::uint64_t g_params_size = 0, g_data_size = 0;
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
WGPUComputePipeline g_pipelines[kPipelines] = {};
// The draw program with mipmap levels (HAS_MIP = true in gs.wgsl) takes as long to translate as all the others together on FXC, so it is built
// in the background after the plain programs; a batch that needs it waits for it (pipeline_of), every other batch never does.
WGPUComputePipeline g_raster_mip = nullptr;
// The draw program for batches whose tile lists are kept per strip (PS2_GPU_STRIPS, STRIPS in gs.wgsl), plain and with mipmap levels (built with
// g_raster_mip); nullptr without strips.
WGPUComputePipeline g_raster_strips = nullptr, g_raster_strips_mip = nullptr;
std::thread *g_raster_mip_thread = nullptr;  // never destroyed: a running thread's destructor at exit would end the program
std::atomic<bool> g_raster_mip_ready{false};
std::mutex g_raster_mip_lock;
// Versions of the plain draw program by what a batch has (gs.wgsl V_TEX, V_SPRITE_TEX, V_TRI_2D, V_CELL, V_DEC, V_UPSCALED, V_TRI, V_LINE;
// raster_variant):
// the code a batch cannot need left out, which the graphics chip runs faster (21/12: on the AMD chip inside a Ryzen at 2x, a screen clear
// 1.9 -> 0.68 ms without the texture code, the full-screen texture passes -22% without the 2D, cell and HD paths; the code that never
// runs still holds the chip's registers). Each is built the first time a batch asks for it, in a thread of its own, one after the other;
// until then the batch runs the plain program, so nothing waits. A batch runs the same code either way (the same picture).
// PS2_GPU_VARIANTS=0: always the plain program. PS2_GPU_VARIANT_TEXT=1 (tests) translates each version from the shader's text with
// all its constants written in (specialise) instead of giving them as pipeline constants: as fast on the AMD chip inside a Ryzen (21/12).
// A batch with a mipmap table has its versions too, built with HAS_MIP (slot key + kVariants): Final Fantasy X's full-screen
// copies carry one (a linear magnification with a nearest reduction) and ran the plain mipmap program.
constexpr int kVariantBits = 9, kVariants = 1 << kVariantBits, kVariantAll = kVariants - 1, kVariantSlots = 2 * kVariants;
std::array<std::atomic<WGPUComputePipeline>, kVariantSlots> g_variant{};
std::array<std::atomic<bool>, kVariantSlots> g_variant_asked{};
std::function<WGPUComputePipeline(int)> g_make_variant;   // the build's module and constants (build_pipelines); empty: no variants
std::mutex g_variant_lock;
std::condition_variable g_variant_cv;
std::deque<int> g_variant_queue;
std::thread *g_variant_thread = nullptr;   // never destroyed (as g_raster_mip_thread)
std::atomic<unsigned> g_variant_gen{0};    // a new build of the programs (another scale): the versions of the old one are dropped
// (read at the first draw, not at the program's start: env.txt beside keys.ini sets the PS2_ variables after that)
bool variants_on() { static const bool on = [] { const char *v = std::getenv("PS2_GPU_VARIANTS"); return !(v && std::string(v) == "0"); }(); return on; }
// PS2_GPU_VARIANTS_WAIT=1 (tests): a batch waits for its version instead of running the plain program meanwhile, so a comparison of
// pictures with and without the versions really compares them
bool variants_wait() { static const bool on = [] { const char *v = std::getenv("PS2_GPU_VARIANTS_WAIT"); return v && std::string(v) == "1"; }(); return on; }
std::array<std::atomic<bool>, kVariantSlots> g_variant_done{};
// PS2_GPU_VARIANT_TEXT=1 (tests): the versions translated from the text with their constants written in (specialise)
bool variants_text() { static const bool on = [] { const char *v = std::getenv("PS2_GPU_VARIANT_TEXT"); return v && std::string(v) == "1"; }(); return on; }
// PS2_GPU_VARIANTS_KEEP=<hex bits> (tests): those parts of the draw program are always kept (bisecting a difference between versions)
// PS2_GPU_VARIANTS_DROP=<hex bits> (measuring only: the pictures can come out wrong): those parts are left out of every version, to see
// what the code that a batch has but rarely runs costs
std::uint32_t variants_drop() {
    static const std::uint32_t drop = [] { const char *v = std::getenv("PS2_GPU_VARIANTS_DROP"); return v ? static_cast<std::uint32_t>(std::strtoul(v, nullptr, 16)) & kVariantAll : 0u; }();
    return drop;
}
std::uint32_t variants_keep() {
    static const std::uint32_t keep = [] { const char *v = std::getenv("PS2_GPU_VARIANTS_KEEP"); return v ? static_cast<std::uint32_t>(std::strtoul(v, nullptr, 16)) & kVariantAll : 0u; }();
    return keep;
}

struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
    bool mip = false;  // kRaster only: the batch carries a mipmap table, so it needs the draw program built with HAS_MIP (g_raster_mip)
    bool strips = false;  // kRaster only: the batch's tile lists are kept per strip (g_raster_strips)
    std::uint16_t variant = kVariantAll;  // kRaster only: what the batch has (raster_variant); all bits: the plain program
};

// The variant thread runs below the normal priority: the versions are built beside the game, never in its way (21/12: built at the start
// from the list of the game's versions, warm_variants)
#if defined(_WIN32)
extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
void lower_this_thread() { SetThreadPriority(GetCurrentThread(), -1); }   // THREAD_PRIORITY_BELOW_NORMAL
#elif defined(__linux__)
void lower_this_thread() { sched_param p{}; pthread_setschedparam(pthread_self(), SCHED_BATCH, &p); }
#else
void lower_this_thread() {}
#endif

// A version of the draw program asked for: built in the variant thread (once), the plain program until it is there. A batch's request
// (urgent) goes before the versions of the start's list (warm_variants), and moves one of those to the front when it is still waiting.
void ask_variant(int key, bool urgent = true) {
    bool expected = false;
    if (!g_variant_asked[static_cast<std::size_t>(key)].compare_exchange_strong(expected, true)) {
        if (!urgent || g_variant_done[static_cast<std::size_t>(key)].load(std::memory_order_acquire)) return;
        std::lock_guard<std::mutex> lock(g_variant_lock);
        const auto at = std::find(g_variant_queue.begin(), g_variant_queue.end(), key);
        if (at != g_variant_queue.end() && at != g_variant_queue.begin()) {
            g_variant_queue.erase(at);
            g_variant_queue.push_front(key);
        }
        return;
    }
    std::lock_guard<std::mutex> lock(g_variant_lock);
    if (urgent) g_variant_queue.push_front(key);
    else g_variant_queue.push_back(key);
    if (!g_variant_thread) {
        g_variant_thread = new std::thread([] {
            lower_this_thread();
            for (;;) {
                int k;
                std::function<WGPUComputePipeline(int)> make;
                unsigned gen;
                {
                    std::unique_lock<std::mutex> l(g_variant_lock);
                    g_variant_cv.wait(l, [] { return !g_variant_queue.empty(); });
                    k = g_variant_queue.front();
                    g_variant_queue.pop_front();
                    make = g_make_variant;
                    gen = g_variant_gen.load();
                }
                if (!make) {
                    g_variant_done[static_cast<std::size_t>(k)].store(true, std::memory_order_release);
                    continue;
                }
                const auto start = std::chrono::steady_clock::now();
                WGPUComputePipeline p = make(k);
                std::lock_guard<std::mutex> l(g_variant_lock);
                if (gen != g_variant_gen.load()) {   // built for programs that are gone
                    if (p) wgpuComputePipelineRelease(p);
                    continue;
                }
                g_variant[static_cast<std::size_t>(k)].store(p, std::memory_order_release);
                g_variant_done[static_cast<std::size_t>(k)].store(true, std::memory_order_release);
                std::fprintf(stderr, "[gpu] draw program version %03X%s (%s%s%s%s%s%s%s%s%s) %s in %.0f ms\n", k & kVariantAll, k >= kVariants ? " with mipmaps" : "",
                             k & 1 ? "textures" : "no textures",
                             k & 2 ? ", 2D sprites" : "", k & 4 ? ", 2D triangles" : "", k & 8 ? ", cells" : "", k & 16 ? ", decoded" : "",
                             k & 32 ? ", upscaled pictures" : "", k & 64 ? ", triangles" : "", k & 128 ? ", lines or points" : "", k & 256 ? ", sprites" : "",
                             p ? "compiled" : "FAILED (the plain one goes on)",
                             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            }
        });
    }
    g_variant_cv.notify_one();
}

// PS2_GPU_VARIANT_LIST=<file> (the launcher: assets/effects/gpu-variants.txt, the versions seen in play tests of the whole game: a hex key
// a line, "m" after it for a mipmap one): all are built at the start, one after the other in the variant thread, behind any a batch asks
// for. A version built for the first time took 0.7-1.2 s on an RTX 4090 and 2-4 s on the AMD chip inside a Ryzen, and the first battle
// entry asks for ten of them at once: until each was there the plain program ran and the entry stuttered (21/12, up to 96 ms a picture
// on the RTX 4090 with the driver's cache empty, as after every update). The driver keeps what it compiled on the disk, so from the
// second start the list takes a few ms a version. PS2_GPU_VARIANT_LIST=0 leaves the list out.
void warm_variants() {
    static const std::string path = [] { const char *v = std::getenv("PS2_GPU_VARIANT_LIST"); return std::string(v ? v : ""); }();
    if (path.empty() || path == "0") return;
    std::FILE *f = os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[gpu] no list of the draw program's versions at %s\n", path.c_str());
        return;
    }
    char line[128];
    int n = 0;
    while (std::fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        unsigned key = 0;
        char m[8] = {};
        const int got = std::sscanf(line, "%x %7s", &key, m);
        if (got < 1 || key > static_cast<unsigned>(kVariantAll) || key == static_cast<unsigned>(kVariantAll)) continue;
        ask_variant(static_cast<int>(key) | (got == 2 && m[0] == 'm' ? kVariants : 0), false);
        ++n;
    }
    std::fclose(f);
    std::fprintf(stderr, "[gpu] %d versions of the draw program to build beside the game (%s)\n", n, path.c_str());
}

// The program a draw command runs. A batch with a mipmap table runs the HAS_MIP program, and waits here, once, until it is built.
WGPUComputePipeline pipeline_of(const Command &c) {
    if (c.pipeline != kRaster) return g_pipelines[c.pipeline];
    if (!c.strips && c.variant != kVariantAll && variants_on()) {
        const int slot = c.variant | (c.mip ? kVariants : 0);
        if (WGPUComputePipeline v = g_variant[slot].load(std::memory_order_acquire)) return v;
        ask_variant(slot);
        if (variants_wait()) {
            while (!g_variant_done[slot].load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (WGPUComputePipeline v = g_variant[slot].load(std::memory_order_acquire)) return v;
        }
    }
    if (!c.mip) return c.strips ? g_raster_strips : g_pipelines[kRaster];
    if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_raster_mip_lock);
        if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
            const auto start = std::chrono::steady_clock::now();
            if (g_raster_mip_thread && g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
            g_raster_mip_ready.store(true, std::memory_order_release);
            std::fprintf(stderr, "[gpu] waited %.0f ms for the mipmap draw program\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
    }
    if (c.strips) return g_raster_strips_mip ? g_raster_strips_mip : g_raster_strips;
    return g_raster_mip ? g_raster_mip : g_pipelines[kRaster];
}

struct CommandInfo {
    std::size_t index;
    std::uint32_t values[8];
};
std::vector<CommandInfo> g_command_info;

// PS2_HITCH_LOG=<ms>: what the graphics chip was given between two pictures (commands and workgroups per kind, bytes of data), kept for the
// last few pictures, so a slow hand-over can say what the chip was busy with (the Intel driver has no timestamp queries here).
struct HitchWork {
    std::uint32_t commands[16] = {};
    std::uint64_t groups[16] = {};
    std::uint64_t arena_bytes = 0;
    std::uint32_t submits = 0;
};
HitchWork g_hitch_now, g_hitch_before[3];

// PS2_GPU_BENCH=<vblank>,<reps>: measuring aid (docs/speed.md, "Measuring the chip"). Keeps the chip work of the frame ending at that vblank, then replays it
// many times from the same starting memory and times it, kind of work by kind of work and drawing run by drawing run.
struct BenchInfo {
    std::size_t index = 0;
    std::uint32_t prims = 0, tiles = 0, entries = 0, snapshot = 0;
    std::uint32_t kinds[4] = {};  // triangles, sprites, lines, points
    std::uint32_t textured = 0, blended = 0, ztest = 0, zwrite = 0, atest = 0, bilinear = 0, fog = 0, date = 0;
    std::uint32_t fpsm = 0, tpsm = 0, setups = 0;
    double area = 0, bbox = 0;  // pixels the shapes cover (triangles: from their area, sprites: the rectangle) and pixels in their bounding boxes
};
struct BenchSubmit {
    std::vector<Command> commands;
    std::vector<std::uint32_t> params, arena;
    std::vector<BenchInfo> info;
};
struct Bench {
    bool configured = false, capturing = false, done = false;
    std::uint64_t vblank = 0, reps = 20;
    int tries = 0;  // empty frames skipped before the bench gives up
    std::vector<BenchSubmit> subs;
    WGPUBuffer vram_copy = nullptr;
} g_bench;
std::vector<BenchInfo> g_bench_info;
std::uint64_t g_vblanks = 0;

// PS2_BATCH_LOG=1: once per frame, why the drawing batches ended (docs/speed.md, "The arena dip")
enum Why { kWhyKey, kWhyTexel, kWhyUnder, kWhyOverlap, kWhyZ, kWhyUpload, kWhyClut, kWhyCopy, kWhySize, kWhyFlush,
kWhyRoute,
kWhys };
const char *const kWhyName[kWhys] = {"buffers", "texel", "drawn-under", "overlap", "depth", "upload", "palette", "copy", "size", "other"
, "route"
};
Why g_why = kWhyFlush;
std::uint32_t g_why_runs[kWhys] = {}, g_why_prims[kWhys] = {};
const bool g_batch_log = std::getenv("PS2_BATCH_LOG") != nullptr;
const unsigned long long g_batch_log_frame = std::getenv("PS2_BATCH_LOG") ? std::strtoull(std::getenv("PS2_BATCH_LOG"), nullptr, 10) : 0;  // >1: print every "drawn-under" end of that frame
// PS2_GPU_WGPU_TIME=<frames>: the drawing thread's time inside each kind of wgpu call (wall clock, so the waits show as waits), and the
// calls, per frame, printed every <frames> vblanks (default 300). Off: one predictable branch per call site.
namespace wt {
enum Kind { kEncoder, kBeginPass, kSetPipeline, kSetGroup, kDispatch, kEndPass, kRenderPass, kFinish, kSubmit, kWrite, kPoll, kAcquire, kPresent,
            kWait, kCopy, kDrain, kKinds };
const char *const kName[kKinds] = {"create encoder", "begin compute pass", "set pipeline", "set bind group", "dispatch", "end compute pass", "present pass encode",
                                   "finish", "submit", "write buffer", "poll", "acquire (wait)", "present", "read-back waits", "copy/map other",
                                   "waiting for the submit thread"};
std::uint64_t g_post_ns = 0, g_post_jobs = 0;  // the submit thread's totals at the block's start (post::State)
bool post_totals(std::uint64_t &ns, std::uint64_t &jobs);
const unsigned g_every = [] {
    const char *v = std::getenv("PS2_GPU_WGPU_TIME");
    return v ? std::max(1u, static_cast<unsigned>(std::strtoul(v, nullptr, 10) ? std::strtoul(v, nullptr, 10) : 300)) : 0u;
}();
const bool g_on = g_every != 0;
std::uint64_t g_ns[kKinds] = {}, g_cpu[kKinds] = {}, g_calls[kKinds] = {}, g_bytes = 0, g_frames = 0, g_submits = 0;
std::chrono::steady_clock::time_point g_since;
double g_cpu_since = 0;
// The thread's own processor clock for the calls that may wait (not per dispatch: the clock costs a little): on Windows the thread's
// cycle counter, which counts at the time-stamp counter's rate (calibrated against the wall clock below), elsewhere CLOCK_THREAD_CPUTIME_ID in ns.
#if defined(_WIN32) && defined(__x86_64__)
extern "C" __declspec(dllimport) int __stdcall QueryThreadCycleTime(void *thread, unsigned long long *cycles);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
std::uint64_t cpu_ticks() {
    unsigned long long c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}
double ticks_per_ns() {  // the time-stamp counter against the wall clock, measured once over 50 ms
    static const double rate = [] {
        const auto t0 = std::chrono::steady_clock::now();
        const std::uint64_t c0 = __builtin_ia32_rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const std::uint64_t c1 = __builtin_ia32_rdtsc();
        return static_cast<double>(c1 - c0) / static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }();
    return rate;
}
#elif defined(CLOCK_THREAD_CPUTIME_ID)
std::uint64_t cpu_ticks() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(t.tv_nsec);
}
double ticks_per_ns() { return 1.0; }
#else
std::uint64_t cpu_ticks() { return 0; }
double ticks_per_ns() { return 1.0; }
#endif
constexpr bool kClocked[kKinds] = {false, false, false, false, false, true, true, true, true, true, true, true, true, true, true, true};
struct Scope {
    Kind kind;
    std::chrono::steady_clock::time_point from;
    std::uint64_t cpu_from = 0;
    explicit Scope(Kind k) : kind(k) {
        if (!g_on) return;
        from = std::chrono::steady_clock::now();
        if (kClocked[k]) cpu_from = cpu_ticks();
    }
    ~Scope() {
        if (!g_on) return;
        if (kClocked[kind]) g_cpu[kind] += cpu_ticks() - cpu_from;
        g_ns[kind] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
        ++g_calls[kind];
    }
};
void restart() {
    for (int k = 0; k < kKinds; ++k) g_ns[k] = g_cpu[k] = g_calls[k] = 0;
    g_bytes = g_submits = 0;
    g_since = std::chrono::steady_clock::now();
    g_cpu_since = ps2::hitch::thread_cpu_ms();
    post_totals(g_post_ns, g_post_jobs);
}
// One line per block: wall ms a vblank, the thread's processor ms a vblank (GetThreadTimes / CLOCK_THREAD_CPUTIME_ID), and per kind of call
// "wall/processor ms (calls)" a vblank; the processor part only for the calls that may wait. Own work = thread processor ms - the calls' processor ms.
void frame() {
    if (!g_on) return;
    ++g_frames;
    if (g_frames <= g_every) {  // the first block only starts the clock: start-up and warm-up are left out
        if (g_frames == g_every) ticks_per_ns(), restart();
        return;
    }
    if (g_frames % g_every) return;
    const double f = g_every, wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_since).count() / f;
    const double thread = (ps2::hitch::thread_cpu_ms() - g_cpu_since) / f, rate = ticks_per_ns();
    double sum = 0, sum_cpu = 0;
    for (int k = 0; k < kKinds; ++k) {
        sum += static_cast<double>(g_ns[k]) / 1e6 / f;
        sum_cpu += kClocked[k] ? static_cast<double>(g_cpu[k]) / rate / 1e6 / f : static_cast<double>(g_ns[k]) / 1e6 / f;
    }
    std::fprintf(stderr, "[wgpu-time] %u vblanks: %.2f ms a vblank, thread processor %.2f ms, in wgpu %.3f ms (processor %.3f), own work %.2f ms, %.1f submits, %.0f KiB written;",
                 g_every, wall, thread, sum, sum_cpu, thread - sum_cpu, static_cast<double>(g_submits) / f, static_cast<double>(g_bytes) / 1024.0 / f);
    for (int k = 0; k < kKinds; ++k) {
        if (!g_calls[k]) continue;
        if (kClocked[k]) std::fprintf(stderr, " %s %.3f/%.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_cpu[k]) / rate / 1e6 / f, static_cast<double>(g_calls[k]) / f);
        else std::fprintf(stderr, " %s %.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_calls[k]) / f);
    }
    std::uint64_t post_ns = 0, post_jobs = 0;
    if (post_totals(post_ns, post_jobs))
        std::fprintf(stderr, " on the submit thread %.3f ms (%.1f jobs: writes, finish, submit, poll, present)", static_cast<double>(post_ns - g_post_ns) / 1e6 / f,
                     static_cast<double>(post_jobs - g_post_jobs) / f);
    std::fprintf(stderr, "\n");
    restart();
}
inline void write(WGPUQueue queue, WGPUBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (g_on) g_bytes += size;
    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);
}
}  // namespace wt

std::FILE *g_profile_out = nullptr;
std::uint64_t g_profile_from = 0, g_profile_to = 0;
WGPUQuerySet g_profile_queries = nullptr;
WGPUBuffer g_profile_resolve = nullptr, g_profile_read = nullptr;

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    std::uint32_t *grow(std::size_t count) {
        if (used + count > capacity) {
            std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 20);
            while (next < used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (used) std::memcpy(bigger.get(), words.get(), used * 4);
            words = std::move(bigger);
            capacity = next;
        }
        std::uint32_t *at = words.get() + used;
        used += count;
        return at;
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    std::uint32_t *data() { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
} g_arena;
std::uint32_t g_clut_slot = 0, g_clut_loads = 0, g_texflushes = 0;
std::uint32_t g_setup_serials = 0;  // numbers the rebuilds of g_setup_cache

struct Image {
    bool active = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, rrw = 0, total = 0, done = 0, bpp = 32, lead_bits = 0, id = 0;
    std::vector<std::uint8_t> pending;
} g_image;
std::uint32_t g_image_ids = 0;
// A downloaded picture uploaded again (capture_download): the upload under way is followed (paste_watch) and, once it is in and a draw or
// another transfer comes, put back with all its samples (paste_if_due). Defined with the depth round trip.
void paste_watch_begin();
void paste_watch_data(const std::uint8_t *data, std::size_t bytes);
void paste_watch_end();
void paste_if_due();

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

using tiles::Words;

// The shape records of the frame, in the order the batches were flushed, followed by the records of the open batch. draw() writes a record here once
// and the chip reads it from here: at submit this array goes into the data buffer right after the arena (place_shapes), so the records are not copied
// into the arena at flush any more. The open batch sees only its own records (`data()`, `size()` count from `begin`).
// The tile helper reads the records of the batches it builds while this thread goes on appending; when the array has to move to grow, the old block is
// kept until the next submit, where every job is finished (`retired`).
struct Shapes {
    Words words;
    std::size_t begin = 0;  // the first word of the open batch
    std::vector<std::unique_ptr<std::uint32_t[]>> retired;

    void append(const std::uint32_t *from, std::size_t count) {
        if (words.used + count > words.capacity) {
            std::size_t next = std::max<std::size_t>(words.capacity * 2, 1u << 20);
            while (next < words.used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (words.used) std::memcpy(bigger.get(), words.words.get(), words.used * 4);
            if (tiles::backlog()) retired.push_back(std::move(words.words));  // a job may still read the old block: keep it until submit
            words.words = std::move(bigger);
            words.capacity = next;
        }
        std::memcpy(words.words.get() + words.used, from, count * 4);
        words.used += count;
    }
    // the open batch
    std::size_t size() const { return words.used - begin; }
    bool empty() const { return words.used == begin; }
    std::uint32_t *data() { return words.data() + begin; }
    const std::uint32_t *data() const { return words.data() + begin; }
    std::uint32_t &operator[](std::size_t i) { return words[begin + i]; }
    const std::uint32_t &operator[](std::size_t i) const { return words[begin + i]; }
    void clear() { words.used = begin; }  // drops the open batch's records (a batch the card took, a test)
    // flush: the open batch's records stay for the chip; returns their first word
    std::uint32_t commit() {
        const std::size_t at = begin;
        begin = words.used;
        return static_cast<std::uint32_t>(at);
    }
    // submit, once every tile job is finished: the flushed records have been uploaded; the open batch's (if any) move to the front
    void restart() {
        const std::size_t open = size();
        if (open && begin) std::memmove(words.data(), words.data() + begin, open * 4);
        words.used = open;
        begin = 0;
        retired.clear();
    }
} g_shapes;
std::vector<std::uint32_t> g_shape_params;  // the parameter records of this submit's raster commands: word 1 (the records' offset) gets the arena's size added at submit

// The submit thread. wgpu's part of a submit is the same work every frame: copying the frame's data into its staging memory
// (wgpuQueueWriteBuffer, 5 to 8 MB a frame in the fights), turning the recorded commands into the backend's command list
// (wgpuCommandEncoderFinish), the submit, and the present. On Direct3D 12 that is 1.5 to 2.5 ms of the drawing thread a frame. This
// thread does it instead, while the drawing thread goes on with the next frame: submit() records the commands and hands the encoder over,
// with the frame's arena, shape records and parameter records (swapped, not copied), and the surface texture to present.
// Exactness: the queue sees the same operations in the same order. Only one hand-over is in flight, and every other queue or surface
// operation (a buffer write, a read-back, the next acquire, a resize) waits for it first (drain()), so nothing can slip in between.
// PS2_GPU_SUBMIT_THREAD=1 turns it on (off by default, see mode()). Always off in the browser build, with the card path, and with the
// diagnostics that time the present (PS2_PRESENT_LOG, PS2_HITCH_LOG).
namespace post {
struct Job {
    WGPUCommandEncoder enc = nullptr;
    WGPUTexture texture = nullptr;  // present this surface texture after the submit (with its view)
    WGPUTextureView view = nullptr;
    WGPUBuffer data = nullptr, params = nullptr;
    bool measure = false, writes = false;  // writes: the job writes the arena, shape and parameter records first
    int map_batch = -1;                    // measure: the batch of timestamps this submit completes, mapped after it
    bool blit = false;                     // and before them present()'s picture parameters
    std::uint32_t blit_words[16] = {};
    Arena arena;
    Words shapes;
    std::size_t shape_words = 0;
    std::vector<std::array<std::uint32_t, kParamStride / 4>> records;
};
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    bool busy = false;
    Job job;
    std::atomic<std::uint64_t> ns{0}, jobs{0};  // the thread's time in jobs, for PS2_GPU_WGPU_TIME
};
State *g_state = nullptr;  // made at the first hand-over and never freed (a detached thread may still wait on it at exit)
void drain();
WGPUTexture g_present_texture = nullptr;  // present() sets it around submit(view): the texture the job presents and releases
bool g_presented_async = false;           // the last submit() handed its picture over: the job presents it
std::uint32_t g_blit[16] = {};            // present()'s picture parameters for the present pass (and SMAA's, 8 to 15), written by the next submit
bool g_blit_pending = false;
// 0 off, 1 everything on the submit thread, 2 the writes stay on the drawing thread. Off by default on Windows and macOS: on a laptop with Intel graphics it frees
// the drawing thread but costs the emulation thread 1 to 2 ms a frame (two fast cores, now four busy threads), and Silent Hill 2, held by that
// thread, lost 1.5 % with it on (the God of War fights, held by the chip, gained 0.5 to 1 %). On by default on Linux (measured on a 16-thread
// desktop in a window, limit off: God of War ship +14 %, film +7 %, Silent Hill 2 a tie); PS2_GPU_SUBMIT_THREAD=0 turns it off there.
int mode() {
#ifdef __EMSCRIPTEN__
    return 0;
#else
    static const int m = [] {
        const char *v = std::getenv("PS2_GPU_SUBMIT_THREAD");
        if (std::getenv("PS2_PRESENT_LOG")) return 0;
#ifdef __linux__
        const int def = 1;
#else
        const int def = 0;
#endif
        const int r = v ? std::atoi(v) : def;
        if (r != 0 && !v) std::fprintf(stderr, "[gpu] submit thread on by default (PS2_GPU_SUBMIT_THREAD=0 turns it off)\n");
        return r;
    }();
    return m;
#endif
}
bool enabled() { return mode() != 0; }
}  // namespace post

struct Batch {
    Shapes &prims = g_shapes;
    std::vector<std::uint32_t> setups;
    std::vector<std::uint32_t> mips;  // kMipWords per setup, the same index as `setups` (make_mip)
    bool any_mip = false;             // a setup of the batch has mipmap words that are not zero: the table goes to the chip
    std::uint32_t setup_serial = 0;  // the cache serial of the setup that is the last one of `setups`; 0: none (see draw)
    bool setup_no_mip = false;       // that last setup went without the cache's mipmap words (mip_unused)
    std::uint64_t key = ~0ull;
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false;
    int route = 0;  // 1 when the card path draws this batch, else the painter
    std::uint32_t texflushes = 0;
    int rx0 = 0, ry0 = 0, rx1 = -2, ry1 = -2;
    Range fb_range, z_range;
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, clut = ~0u, serial = 0;
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t mip[kMipWords] = {};
    std::uint32_t mip_top = 0;  // the highest mip level a pixel of this setup can read (make_mip); 0: only the base texture
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
    Range tex;
    int route = 0;  // hw::live_route of this setup: 0 painter, 1 card, 2 either
    int look = -1;  // hw::live_look of this setup
    bool waits = false;  // routed to the painter only because a pipeline was still being made: ask again when one finishes
    std::uint64_t ready_seen = 0;
} g_setup_cache;

struct PreOp {
    bool clut = false;
    std::uint32_t rec[12] = {};
    Range range;
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, image = 0;
    mutable std::vector<std::uint32_t> blocks;  // the blocks of graphics memory (256 bytes each) the upload writes, sorted (upload_blocks)
    mutable int blocks_state = 0;               // 0 not listed yet, 1 listed, 2 cannot be listed (too many, or the box wraps)
};

bool uploads_overlap(const PreOp &a, const PreOp &b);  // (defined after for_cells)

// Uploads and CLUT loads run before the pending primitive batch unless they touch memory it reads or writes.
std::vector<PreOp> g_pre;
std::vector<Range> g_batch_reads;

// The words of graphics memory that the sprites of the open batch write, one bit per 32-bit word. The page and box tests that cut a batch
// before a shape that reads what the batch draws are all that most shapes need, but a sprite that reads memory in another layout than the frame (Metal
// Gear Solid 3 expands 8-bit indices in place into 32-bit pixels, 7,168 sprites of 16 pixels per frame) touches the same pages as the sprites before it
// and almost never the same words. The set is built when the first such sprite asks (from every shape of the batch, which must all be small sprites)
// and then grows with each sprite that joins; state 2 means a shape the set cannot hold is in the batch, and then the old tests decide alone.
struct Exact {
    std::vector<std::uint64_t> written;
    std::vector<std::uint32_t> dirty;  // the parts of `written` that are not zero, so a reset does not clear 128 KB
    int state = 0;                     // 0 not built, 1 holds every shape of the batch, 2 cannot
    Range reads;                       // state 1: the range of bytes that the reads of the region-repeat sprites of the batch span (what their snapshot has to cover)
    bool reads_ok = true;              // false when one of those sprites cannot be listed: the snapshot then takes the whole texture
    Range pending;                     // the reads of the sprite exact_clear just allowed, until exact_follow has seen it appended
    bool pending_valid = false;
    std::uint32_t tests = 0, merged = 0, hazards = 0, refused = 0;  // PS2_BATCH_LOG: sprites asked, joined, kept out by a real overlap, kept out because no exact set could be made
    std::uint64_t ns[2] = {};                                         // PS2_BATCH_LOG: processor time spent asking (exact_clear) and following (exact_follow)
} g_exact;

// Adds the time of its scope to g_exact.ns[which] when PS2_BATCH_LOG is on.
struct ExactTimer {
    bool on;
    int which;
    std::chrono::steady_clock::time_point start;
    explicit ExactTimer(int w);
    ~ExactTimer();
};
std::vector<std::uint32_t> g_swizzle;  // the processor's copy of the shader's address tables (swizzle_tables)

ExactTimer::ExactTimer(int w) : on(g_batch_log), which(w), start(g_batch_log ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
ExactTimer::~ExactTimer() {
    if (on) {
        const auto d = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        g_exact.ns[which] += d;
    }
}

void exact_reset() {
    for (const std::uint32_t i : g_exact.dirty) g_exact.written[i] = 0;
    g_exact.dirty.clear();
    g_exact.state = 0;
    g_exact.reads = Range{};
    g_exact.reads_ok = true;
    g_exact.pending_valid = false;
}

// The shader's addr() (gs.wgsl) for the format words `f` of a setup (fmt_words): the word of graphics memory that texel or pixel (x, y) lives in.
std::uint32_t word_at(const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit);
    return (a & 0x3FFFFFu) >> 2;
}

constexpr std::uint32_t kExactPixels = 1024;  // the largest sprite whose pixels are listed word by word, and the most texels one sprite is asked about

// The whole texel coordinates (before the wrap mode, `lo` to `hi` on each axis) that the pixels of a sprite can read, worked out the way the draw program does it
// (shade_at, sample in gs.wgsl): a pixel's position is x + j / SCALE (upscaled, moved back by (1 - 1 / SCALE) / 2), the texture coordinate is linear in it, a nearest read takes floor(u) and a bilinear one the
// four texels from floor(u - 0.5) on. A texel more on each side only where the 32-bit float arithmetic of the draw program may not give exactly the number worked out here: in
// the plain case (texture coordinates in 12.4 fixed point, a sprite whose width in pixels is a power of two) every step is exact and a coordinate that lies on a texel edge
// (the usual half-texel offset of a bilinear sprite) is not widened, so the sprite does not touch the row above it.
bool sprite_taps(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, int lo[2], int hi[2]) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 2u)) return false;
    const bool fst = setup[0] & 16u, bilinear = setup[0] & 16384u;
    float f[4], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const double samples = static_cast<double>(g_scale);
    for (int axis = 0; axis < 2; ++axis) {
        const double origin = f[axis], d = f[2 + axis], a = uv[axis], b = uv[3 + axis];
        const int from = axis ? miny : minx, to = axis ? maxy : maxx;
        double k = 1.0 / 16.0;
        bool exact = true;
        if (!fst) {
            double q = uv[5];
            if (q == 0.0) q = 1.0;
            k = static_cast<double>(1u << (axis ? (setup[15] >> 8) : (setup[15] & 0xFFu))) / q;
            exact = false;
        }
        int exponent;
        if (!(std::fabs(d) < 4096.0) || (d != 0.0 && std::frexp(std::fabs(d), &exponent) != 0.5) || to - from > 63 || !(std::fabs(a) < 32768.0) || !(std::fabs(b) < 32768.0) || (g_scale != 1 && g_scale != 2)) exact = false;
        const auto at = [&](double p) { return (a + (b - a) * (d != 0.0 ? (p - origin) / d : 0.0)) * k; };
        // upscaled, a sample stands for the centre of its place less half a pixel (shade_at), up to (1 - 1 / SCALE) / 2 before x
        const double centre = g_scale > 1 ? 0.5 / samples - 0.5 : 0.0;
        double u0 = at(static_cast<double>(from) + centre), u1 = at(static_cast<double>(to) + (samples - 1.0) / samples);
        if (u0 > u1) std::swap(u0, u1);
        const double m = exact ? 0.0 : 1.0 / 64.0;
        if (!(std::fabs(u0) < 1e6) || !(std::fabs(u1) < 1e6)) return false;
        int l = static_cast<int>(std::floor(u0 - m)), h = static_cast<int>(std::floor(u1 + m));
        if (bilinear) {
            l = std::min(l, static_cast<int>(std::floor(u0 - 0.5 - m)));
            h = std::max(h, static_cast<int>(std::floor(u1 - 0.5 + m)) + 1);
        }
        lo[axis] = l;
        hi[axis] = h;
    }
    return true;
}

// The coordinates one axis reaches through the wrap mode (the shader's wrap_coord) when the whole coordinates `a` to `b` are asked for. False when there would be more than 32.
bool tap_axis(std::uint32_t mode, int a, int b, int size, std::uint32_t minv, std::uint32_t maxv, int *out, int &n) {
    n = 0;
    if (b - a > 31 || (mode == 2 && maxv < minv)) return false;
    for (int t = a; t <= b; ++t) {
        int r;
        switch (mode) {
        case 0: r = t & (size - 1); break;
        case 1: r = std::clamp(t, 0, size - 1); break;
        case 2: r = std::clamp(t, static_cast<int>(minv), static_cast<int>(maxv)); break;
        default: r = static_cast<int>((static_cast<std::uint32_t>(t) & minv) | maxv); break;
        }
        bool seen = false;
        for (int i = 0; i < n && !seen; ++i) seen = out[i] == r;
        if (!seen) out[n++] = r;
    }
    return true;
}

// Calls visit(word) for every word of graphics memory that the texture reads of a sprite can touch (the same word may come more than once). False, with nothing
// visited, when they cannot be listed: not a sprite, not textured, or more than kExactPixels texels.
template <typename Visit>
bool sprite_reads(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Visit visit) {
    if (g_swizzle.empty()) return false;
    int lo[2], hi[2], us[32], vs[32], nu, nv;
    if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi) ||
        !tap_axis((setup[7] >> 24) & 3u, lo[0], hi[0], 1 << (setup[15] & 0xFFu), setup[18] & 0xFFFFu, setup[18] >> 16, us, nu) ||
        !tap_axis((setup[7] >> 26) & 3u, lo[1], hi[1], 1 << (setup[15] >> 8), setup[19] & 0xFFFFu, setup[19] >> 16, vs, nv) || nu * nv > static_cast<int>(kExactPixels))
        return false;
    for (int j = 0; j < nv; ++j)
        for (int i = 0; i < nu; ++i) visit(word_at(setup + 25, static_cast<std::uint32_t>(us[i]), static_cast<std::uint32_t>(vs[j])));
    return true;
}

// A textured sprite whose draw program reads (u & MINU) | MAXU on an axis: the range its reads span is not the range of its corners.
bool region_repeat(const std::uint32_t *setup) { return (setup[0] & 2u) && ((((setup[7] >> 24) & 3u) == 3u) || (((setup[7] >> 26) & 3u) == 3u)); }

// The words from the first to the last that the texture reads of a sprite can touch, as a range of bytes; false when they cannot be listed.
bool sprite_read_range(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &out) {
    std::uint32_t first = ~0u, last = 0;
    if (!sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            first = std::min(first, word);
            last = std::max(last, word);
        }))
        return false;
    out = Range{};
    out.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    return true;
}

// Adds the words a sprite of the batch writes in the frame (every pixel of its box). False when the shape is no sprite, is larger than kExactPixels, or the frame is not a
// colour format. The depth buffer is not listed: a read that comes near it cuts the batch by pages (draw).
bool exact_add(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3];
    if ((rec[1] & kKindMask) != 1 || (fpsm != PSMCT32 && fpsm != PSMCT24 && fpsm != PSMCT16 && fpsm != PSMCT16S)) return false;
    const std::uint32_t x0 = rec[2] & 0xFFFFu, y0 = rec[2] >> 16, x1 = rec[3] & 0xFFFFu, y1 = rec[3] >> 16;
    if (x1 < x0 || y1 < y0 || static_cast<std::uint64_t>(x1 - x0 + 1) * (y1 - y0 + 1) > kExactPixels) return false;
    Exact &e = g_exact;
    for (std::uint32_t y = y0; y <= y1; ++y)
        for (std::uint32_t x = x0; x <= x1; ++x) {
            const std::uint32_t word = word_at(setup + 30, x, y);
            std::uint64_t &part = e.written[word >> 6];
            if (!part) e.dirty.push_back(word >> 6);
            part |= 1ull << (word & 63u);
        }
    return true;
}

void exact_fail() {
    exact_reset();
    g_exact.state = 2;
}

// Adds a region-repeat sprite's reads to the range the batch's snapshot has to cover; with `known` the range was just worked out by exact_clear.
void exact_reads(const std::uint32_t *rec, const std::uint32_t *setup, bool known) {
    Exact &e = g_exact;
    if (!region_repeat(setup)) return;
    Range r;
    if (known) r = e.pending;
    else if (!sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r)) {
        e.reads_ok = false;
        return;
    }
    e.reads.add(r.lo, r.hi);
}

// Called after a shape joined the batch: the set follows it, or is given up for this batch.
void exact_follow(const std::uint32_t *rec, const std::uint32_t *setup) {
    Exact &e = g_exact;
    const bool known = e.pending_valid;
    e.pending_valid = false;
    if (e.state != 1) return;
    const ExactTimer timer(1);
    if (!exact_add(rec, setup)) exact_fail();
    else exact_reads(rec, setup, known);
}

// True when the sprite about to join the batch (`rec` with its box, before it is appended) reads no word that a shape of the batch writes in the frame, so that every read of
// the batch copy is also what the shapes in drawing order would have read; `reads` is the range of bytes its reads span. False means a word is shared, or "cannot say": the old
// tests decide. (The depth buffer is judged by pages by the caller.)
bool exact_clear(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &reads) {
    Exact &e = g_exact;
    const ExactTimer timer(0);
    ++e.tests;
    e.pending_valid = false;
    if (g_swizzle.empty()) {
        ++e.refused;
        return false;
    }
    if (e.state == 0) {
        Batch &b = g_batch;
        if (e.written.empty()) e.written.assign(kMemorySize / 4 / 64, 0);
        e.state = 1;
        const std::size_t prims = b.prims.size() / kPrimWords;
        for (std::size_t i = 0; i < prims && e.state == 1; ++i) {
            const std::uint32_t *r = b.prims.data() + i * kPrimWords;
            const std::uint32_t *rs = b.setups.data() + r[0] * kSetupWords;
            if (!exact_add(r, rs)) exact_fail();
            else exact_reads(r, rs, false);
        }
    }
    bool shared = false;
    std::uint32_t first = ~0u, last = 0;
    if (e.state != 1 || !sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            shared = shared || (e.written[word >> 6] >> (word & 63u)) & 1u;
            first = std::min(first, word);
            last = std::max(last, word);
        })) {
        ++e.refused;
        return false;
    }
    if (shared) {
        ++e.hazards;
        return false;
    }
    reads = Range{};
    reads.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    e.pending = reads;
    e.pending_valid = true;
    ++e.merged;
    return true;
}

int g_tile = 8;  // pixels along one side of a screen tile (one workgroup of the raster program): 8 was the cheaper of 16, 8 and 4 on the arena and hall test frames; PS2_TILE=4, 8 or 16 to try others
int g_tile_env = 0;  // PS2_TILE, else 0: the tile follows the scale (tile_for_scale)
// 16-pixel tiles from 3x up: Final Fantasy X's battle transition (about 1 900 shards over the whole screen, 18 000 shapes a picture) made
// tile lists of ~30 MB a picture at 4x with 8-pixel tiles, built on the processor (the window thread took 27-30 ms a picture on a Ryzen 9
// 7950X3D: 520 hitches in 4 s); with 16 none, the processor's time in the transition 16.4 -> 10.8 ms a frame, and the graphics card's time the
// same (walk 2.9 ms a frame either way, transition 21.8 -> 21.2 ms) (claude_debug/g68, g70, g71)
int tile_for_scale(std::uint32_t scale) { return g_tile_env ? g_tile_env : scale >= 3 ? 16 : 8; }
// PS2_GPU_STRIPS=1: the tile lists are kept per two pixel rows of a tile (tiles.hpp, configure), so each group of 16 threads of the raster program walks only
// the shapes whose box reaches its rows (STRIPS in gs.wgsl). Off by default; =0 turns it off.
bool g_strips = false;
// PS2_GPU_STRIPS=2: split tiles (SPLIT in gs.wgsl): the lists stay per tile, but every strip of two rows is drawn by a workgroup of its own that walks
// its tile's whole list. The processor's work is that of strips off; the batches run the strip programs (g_raster_strips, built with SPLIT), so
// Command::strips is set for every batch. Off by default; tiles of 4 or 8 pixels, not with the card path.
bool g_split = false;
bool g_split_wanted = false;  // split tiles asked for (PS2_GPU_STRIPS=2, Intel): only with tiles of 4 or 8 pixels
const char *g_split_why = "";
double g_strip_ratio = 4.0;  // see PS2_GPU_STRIPS_RATIO in init

WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: case PSMT8H: return 8;
    case PSMT4: case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

void page_size(std::uint32_t psm, std::uint32_t &pw, std::uint32_t &ph) {
    switch (psm) {
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: pw = 64; ph = 64; break;
    case PSMT8: pw = 128; ph = 64; break;
    case PSMT4: pw = 128; ph = 128; break;
    default: pw = 64; ph = 32; break;
    }
}

Range region(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(std::min(page(x0, y0), static_cast<std::uint64_t>(bp) * 256), page(x1, y1) + 8192);
    return r;
}

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params(const std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::size_t i = 0;
    for (std::uint32_t v : values) record[i++] = v;
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

void dispatch_linear(Pipeline p, std::uint32_t items, std::uint32_t param) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    g_commands.push_back({p, std::min(groups, 1024u), (groups + 1023) / 1024, param});
}

constexpr std::uint32_t kCacheWords = 4u << 20;
constexpr std::size_t kCacheMinBytes = 256;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
    std::uint64_t uid;  // a number no other entry ever had: two uploads that find the same entry uploaded the same bytes (the decode cache's identities)
};

WGPUBuffer g_cache = nullptr;
std::vector<std::uint32_t> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
std::unordered_multimap<std::uint64_t, CacheEntry *> g_cache_index;
std::unordered_map<std::uint64_t, std::uint32_t> g_cache_seen;
std::uint32_t g_cache_head = 0;
std::uint64_t g_serial = 1;
std::uint64_t g_cache_uids = 0, g_cache_uid = 0;  // entries made so far; the uid of the entry the last cache_find / cache_insert gave

std::uint64_t content_key(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = static_cast<std::uint64_t>(n) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xBF58476D1CE4E5B9ull;
    };
    const std::size_t step = std::max<std::size_t>(8, (n / 64) & ~static_cast<std::size_t>(7));
    std::uint64_t v;
    for (std::size_t i = 0; i + 8 <= n; i += step) {
        std::memcpy(&v, p + i, 8);
        mix(v);
    }
    v = 0;
    std::memcpy(&v, p + n - std::min<std::size_t>(n, 8), std::min<std::size_t>(n, 8));
    mix(v);
    return h;
}

bool cache_find(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto [first, last] = g_cache_index.equal_range(key);
    for (auto it = first; it != last; ++it) {
        CacheEntry &e = *it->second;
        if (e.bytes != n || std::memcmp(g_cache_copy.data() + e.offset, bytes, n) != 0) continue;
        e.used = g_serial;
        offset = e.offset;
        g_cache_uid = e.uid;
        return true;
    }
    return false;
}

bool cache_insert(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto words = static_cast<std::uint32_t>((n + 3) / 4 + 1);
    if (words > kCacheWords / 4) return false;
    const auto evict_front = [] {
        CacheEntry &front = g_cache_ring.front();
        if (front.used == g_serial) return false;
        const auto [first, last] = g_cache_index.equal_range(front.key);
        for (auto it = first; it != last; ++it)
            if (it->second == &front) {
                g_cache_index.erase(it);
                break;
            }
        g_cache_ring.pop_front();
        return true;
    };
    if (g_cache_head + words > kCacheWords) {
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head)
            if (!evict_front()) return false;
        g_cache_head = 0;
    }
    while (!g_cache_ring.empty() && g_cache_ring.front().offset < g_cache_head + words)
        if (!evict_front()) return false;
    offset = g_cache_head;
    std::uint32_t *to = g_cache_copy.data() + offset;
    to[words - 1] = 0;
    to[words - 2] = 0;
    std::memcpy(to, bytes, n);
    post::drain();
    wt::write(g_queue, g_cache, static_cast<std::uint64_t>(offset) * 4, to, static_cast<std::uint64_t>(words) * 4);
    g_cache_ring.push_back({key, offset, words, n, g_serial, ++g_cache_uids});
    g_cache_uid = g_cache_uids;
    g_cache_index.emplace(key, &g_cache_ring.back());
    g_cache_head += words;
    return true;
}

std::uint32_t arena_append(const void *bytes, std::size_t size) {
    const std::uint32_t offset = static_cast<std::uint32_t>(g_arena.size());
    const std::size_t words = (size + 3) / 4 + 1;
    std::uint32_t *to = g_arena.grow(words);
    to[words - 2] = 0;
    to[words - 1] = 0;
    std::memcpy(to, bytes, size);
    return offset;
}

float u2f(std::uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

bool reads_own_word(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3], tpsm = setup[14];
    if ((rec[1] & kKindMask) != 1 || (setup[0] & (16u | 16384u)) != 16u || setup[12] != setup[1] || setup[13] != setup[2]) return false;
    float f[6], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const float du = (uv[3] - uv[0]) / 16.0f, dv = (uv[4] - uv[1]) / 16.0f;
    if (f[2] == 0.0f || f[3] == 0.0f || std::fabs(du - f[2]) > 0.0005f * std::fabs(f[2]) || std::fabs(dv - f[3]) > 0.0005f * std::fabs(f[3])) return false;
    const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16), x1 = static_cast<int>(rec[3] & 0xFFFFu), y1 = static_cast<int>(rec[3] >> 16);
    const auto texel = [](float a, float b, float origin, float span, int p) {
        return static_cast<int>(std::floor((a + (b - a) * ((static_cast<float>(p) - origin) / span)) / 16.0f));
    };
    for (const int y : {y0, y1})
        if (texel(uv[1], uv[4], f[1], f[3], y) != y) return false;
    const int ox = texel(uv[0], uv[3], f[0], f[2], x0) - x0;
    if (texel(uv[0], uv[3], f[0], f[2], x1) - x1 != ox) return false;
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    // A 16-bit sprite that reads the other half of its word (x ^ 8, a channel shuffle) reads the batch copy like any other: the pixel at x ^ 8
    // may write that half in the same batch (a second sprite over the other 8 pixels), and nothing orders its write after this read. The pair
    // sits in two different tiles, so no barrier could (follows upstream 7812d21).
    return ox == 0 && (tpsm == fpsm || (wide(fpsm) && wide(tpsm)));
}

// The rectangle of texels (u0..u1, v0..v1, inclusive) that a sprite can read, with a texel to spare on each side for the filter. Whole texture when it
// cannot be said: not a sprite, no texture, or a rectangle that leaves the texture where the wrap mode would bring it round to the other side.
// Clamp (mode 1) may leave it by the spare texel: those reads land on the edge, so the rectangle is cut back to the texture.
bool read_rect(const std::uint32_t *rec, const std::uint32_t *setup, int &u0, int &v0, int &u1, int &v1) {
    const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
    u0 = v0 = 0;
    u1 = tw - 1;
    v1 = th - 1;
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 16u)) return false;
    // Wrap mode 3 (region repeat) reads (u & MINU) | MAXU, which need not lie between the corners of the sprite: no rectangle (repeat_range works out its words instead).
    if (region_repeat(setup)) return false;
    float uv[6];
    std::memcpy(uv, rec + 15, sizeof uv);
    int a0 = static_cast<int>(std::floor(std::min(uv[0], uv[3]) / 16.0f)) - 1, a1 = static_cast<int>(std::ceil(std::max(uv[0], uv[3]) / 16.0f)) + 1;
    int b0 = static_cast<int>(std::floor(std::min(uv[1], uv[4]) / 16.0f)) - 1, b1 = static_cast<int>(std::ceil(std::max(uv[1], uv[4]) / 16.0f)) + 1;
    const auto clamped = [](std::uint32_t mode, int &lo, int &hi, int size) {
        if (lo >= 0 && hi < size) return true;
        if (mode != 1 || lo + 1 < 0 || hi - 1 >= size) return false;
        lo = std::max(lo, 0);
        hi = std::min(hi, size - 1);
        return true;
    };
    if (!clamped((setup[7] >> 24) & 3u, a0, a1, tw) || !clamped((setup[7] >> 26) & 3u, b0, b1, th)) return false;
    u0 = a0;
    v0 = b0;
    u1 = a1;
    v1 = b1;
    return true;
}

// The words from the first to the last that a region-repeat sprite can touch (the rectangle of read_rect does not hold its reads), else the whole texture.
Range repeat_range(const std::uint32_t *rec, const std::uint32_t *setup, const Range &whole) {
    Range r;
    return sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r) ? r : whole;
}

Range pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(page(x0, y0), page(x1, y1) + 8192);
    return r;
}

// a write in format psm over these pages: the high bytes stay as they were in 24-bit formats
void mark_high(const Range &r, std::uint32_t psm) {
    if (psm == 0x01u || psm == 0x31u) return;
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_high_flat[(at >> 13) & 511u] = false;
}

// an upload in format psm: the formats that write the high bytes leave them flat
void upload_high(const Range &r, std::uint32_t psm) {
    if (psm == 0x01u || psm == 0x31u) return;
    const bool high = psm == 0x00u || psm == 0x30u || psm == 0x1Bu || psm == 0x24u || psm == 0x2Cu;
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_high_flat[(at >> 13) & 511u] = high;
}

// a texture in a format read from the high bytes (PSMT8H, PSMT4HL, PSMT4HH) whose pages have them as uploaded
bool high_texture_flat(std::uint32_t psm, const Range &r) {
    if (psm != 0x1Bu && psm != 0x24u && psm != 0x2Cu) return false;
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192)
        if (!g_high_flat[(at >> 13) & 511u]) return false;
    return true;
}

// (diagnostic, PS2_TEX_LOG=3) who made pages count as drawn: g_mark_source names the writer
const char *g_mark_source = "a draw";
void note_marked(std::uint32_t page, bool drawn) {
    static const int level = std::atoi(os::env("PS2_TEX_LOG").c_str());
    static unsigned told = 0;
    static const std::uint64_t from = std::strtoull(os::env("PS2_MARK_FROM").c_str(), nullptr, 10);
    if (level >= 3 && told < 600 && ps2::frames_run() >= from) {
        ++told;
        std::fprintf(stderr, "[gpu] page %u (tbp %x) %s by %s (frame %llu)\n", page, page * 32, drawn ? "drawn" : "uploaded again", drawn ? g_mark_source : "an upload",
                     static_cast<unsigned long long>(ps2::frames_run()));
    }
}
void mark_rendered(const Range &r) {
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192) {
        if (!g_rendered[(at >> 13) & 511u]) note_marked(static_cast<std::uint32_t>((at >> 13) & 511u), true);
        g_rendered[(at >> 13) & 511u] = true;
        g_uploaded[(at >> 13) & 511u] = false;
    }
}

bool all_uploaded(const Range &r) {
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192)
        if (!g_uploaded[(at >> 13) & 511u]) return false;
    return true;
}

bool rendered(const Range &r) {
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192)
        if (g_rendered[(at >> 13) & 511u]) return true;
    return false;
}

// ---- The decode cache -----------------------------------------------------------------------------------------------------
// Decoded textures stay in the first part of the decoded buffer (kCachedWords) across batches, submits and frames, and are used again while what
// they were decoded from is unchanged. "Unchanged" is decided by identities, the idea of the card path's texture identities (hwcache.cpp) written
// again here for the painter: every 256-byte block of graphics memory has a number that is equal when its bytes are equal.
// - A host-to-local upload gives every block it writes completely a number made of where it wrote and which bytes: the upload cache's entry when
//   the bytes are in it (found there byte for byte), a hash of the bytes when the upload is too small for that cache, else a new number. So the same
//   upload again gives the same number whatever happened in between. A block it writes in part (an edge of the rectangle, or a format that keeps
//   bits of the word: 24-bit, 8H, 4HL, 4HH) mixes its old number in.
// - A draw, a local-to-local copy and a loaded state give every page they write a number nobody had (whole pages, a superset of what they write:
//   cheaper than blocks for the full-screen passes). Pages last written by a draw or a copy hold pictures: textures there are decoded per submit as
//   before (the transient part of the buffer) and not kept.
// - A palette load gives the groups of 16 entries it writes in its slot a number made of its parameters and the numbers of the blocks it reads; the
//   slot starts as a copy of the slot before it, as the load program does.
// A decoded texture is found again by its set-up words (base, width, format, size, palette format and start, TEXA, AEM), the folded numbers of every
// block its texels lie in and the numbers of the palette groups it reads. The numbers change in the order of the command stream: an upload or a palette
// load when it is queued (emit_all dispatches every queued one before the batch whose decodes are then planned), a draw after its batch, a copy when it
// is dispatched. Off with PS2_DECODE_CACHE=0; PS2_DECODE_CACHE_STAT=1 prints what it did every 300 frames.
constexpr std::uint32_t kCachedOrder = 23;  // 8 Mi words (32 MB), handed out in powers of two (a decoded texture is 2^(tw + th) words)
constexpr std::uint32_t kCachedWords = 1u << kCachedOrder;
bool g_dec_on = true, g_dec_small = true, g_dec_stat = false;

void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out);

std::uint64_t mix64(std::uint64_t a, std::uint64_t b) {
    std::uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

struct DecStat {
    std::uint64_t walks = 0, cells = 0, picture_walks = 0, asked = 0, found = 0, decoded = 0, decoded_words = 0, pictures = 0, picture_words = 0, evicted = 0, refused = 0, in_place = 0;
} g_dec_count;

struct Identities {
    std::uint64_t block[16384] = {}, block_seq[16384] = {};  // a block's own number and when it was set
    std::uint64_t page[512] = {}, page_seq[512] = {};        // a page's number and when it was set: newer than a block's own, it is the block's
    std::uint64_t touched[512] = {};                         // the last write of any kind into the page
    std::uint64_t block_write[512] = {};                     // the last write of a block's own number in the page
    bool page_drawn[512] = {};
    std::uint64_t seq = 0, fresh = 0;
    std::vector<std::array<std::uint64_t, 32>> slot;  // palette slots: the number of each group of 16 entries
} g_id;

std::uint64_t fresh_id() { return mix64(0xF7E5Bull, ++g_id.fresh) | 1; }

inline std::uint64_t block_id(std::uint32_t b, bool &drawn) {
    const std::uint32_t p = b >> 5;
    if (g_id.page_seq[p] > g_id.block_seq[b]) {
        drawn = drawn || g_id.page_drawn[p];
        return mix64(g_id.page[p], b);
    }
    return g_id.block[b];
}

// Every page the bytes lo .. hi - 1 lie in gets a new number.
void stamp_pages(const Range &r, bool drawn) {
    if (r.hi <= r.lo) return;
    const std::uint64_t first = r.lo >> 13, last = (r.hi - 1) >> 13;
    for (std::uint64_t q = first; q <= last && q - first < 512; ++q) {
        const std::uint32_t p = static_cast<std::uint32_t>(q & 511u);
        g_id.page[p] = fresh_id();
        g_id.page_seq[p] = g_id.touched[p] = ++g_id.seq;
        g_id.page_drawn[p] = drawn;
    }
}

// The blocks of the rectangle x0..x1, y0..y1 of a format (fmt_words `f`), one call per block-sized cell: fn(block, cell x0, y0, x1, y1). A block of
// the GS holds a whole aligned cell of 8 x 8 (32-bit), 16 x 8 (16-bit), 16 x 16 (8-bit) or 32 x 16 (4-bit) pixels.
template <typename Fn> void for_cells(const std::uint32_t *f, std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, Fn &&fn) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u;
    const std::uint32_t bw = pws == 7 ? (phs == 7 ? 32u : 16u) : (phs == 6 ? 16u : 8u), bh = pws == 7 ? 16u : 8u;
    for (std::uint32_t cy = y0 / bh; cy <= y1 / bh; ++cy)
        for (std::uint32_t cx = x0 / bw; cx <= x1 / bw; ++cx) fn(word_at(f, cx * bw, cy * bh) >> 6, cx * bw, cy * bh, cx * bw + bw - 1, cy * bh + bh - 1);
}

bool g_upload_block_test = true;  // PS2_UPLOAD_BLOCK_TEST=0: two uploads of different formats in the same pages always count as overlapping

// The blocks an upload writes: every block a cell of its box lies in (the box covers whole rows from its first to its last, so it is never
// smaller than what is written)
bool upload_blocks(const PreOp &o) {
    if (o.blocks_state) return o.blocks_state == 1;
    o.blocks_state = 2;
    if (g_swizzle.empty() || o.x1 >= 2048 || o.y1 >= 2048 || o.x1 < o.x0 || o.y1 < o.y0) return false;
    if (static_cast<std::uint64_t>(o.x1 - o.x0 + 1) * (o.y1 - o.y0 + 1) > 256u * 1024u) return false;
    std::uint32_t f[5];
    fmt_words(o.rec[2], o.rec[0], o.rec[1], f);
    o.blocks.clear();
    for_cells(f, o.x0, o.y0, o.x1, o.y1, [&](std::uint32_t block, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { o.blocks.push_back(block); });
    std::sort(o.blocks.begin(), o.blocks.end());
    o.blocks.erase(std::unique(o.blocks.begin(), o.blocks.end()), o.blocks.end());
    o.blocks_state = 1;
    return true;
}

bool uploads_overlap(const PreOp &a, const PreOp &b) {
    if (a.image && a.image == b.image) return false;
    if (!a.range.overlaps(b.range.lo, b.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) {
        // Different formats (or buffers) in the same pages: Final Fantasy X uploads ~100 small pieces a frame of 4-bit and 8-bit textures
        // and palettes into shared pages, and the page test made each its own command (85% of the splits; 2026-12-20). They overlap only
        // if they share a block of 256 bytes, which every format fills whole.
        if (!g_upload_block_test || !upload_blocks(a) || !upload_blocks(b)) return true;
        auto i = a.blocks.begin(), j = b.blocks.begin();
        while (i != a.blocks.end() && j != b.blocks.end()) {
            if (*i == *j) return true;
            if (*i < *j) ++i;
            else ++j;
        }
        return false;
    }
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

void everything_fresh() {
    stamp_pages(Range{0, kMemorySize}, false);
    for (auto &s : g_id.slot)
        for (auto &g : s) g = fresh_id();
}

// A host-to-local upload (`rec` as queue_upload builds it: dbp, dbw, dpsm, dsax, dsay, rrw, done, pixels, offset, lead bits, bits per pixel) of
// bytes whose number is `content`. Returns true when any cell's block identity changed.
bool id_upload(const std::uint32_t *rec, std::uint64_t content) {
    const std::uint32_t rrw = rec[5], done = rec[6], pixels = rec[7], psm = rec[2];
    if (!rrw || !pixels) return false;
    const std::uint32_t x0 = rec[3], x1 = rec[3] + rrw - 1, y0 = rec[4] + done / rrw, y1 = rec[4] + (done + pixels - 1) / rrw;
    if (x1 > 2047 || y1 > 2047) {  // wraps around the 2048 x 2048 space: not followed, everything counts as written
        everything_fresh();
        return true;
    }
    const std::uint32_t full0 = rec[4] + (done + rrw - 1) / rrw, full_end = rec[4] + (done + pixels) / rrw;  // the rows written whole
    const bool whole_words = psm != 0x01 && psm != 0x31 && psm != 0x1B && psm != 0x24 && psm != 0x2C;
    std::uint64_t chunk = mix64(content, 0x0B10Cull);
    for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 9}) chunk = mix64(chunk, rec[k]);
    chunk = mix64(chunk, rec[10] & 0x7FFFFFFFu);
    std::uint32_t f[5];
    fmt_words(psm, rec[0], rec[1], f);
    bool changed = false;
    for_cells(f, x0, y0, x1, y1, [&](std::uint32_t b, std::uint32_t cx0, std::uint32_t cy0, std::uint32_t cx1, std::uint32_t cy1) {
        const bool full = whole_words && cx0 >= x0 && cx1 <= x1 && cy0 >= full0 && cy1 < full_end;
        bool drawn = false;
        const std::uint64_t prev = block_id(b, drawn);
        const std::uint64_t next = (full ? mix64(chunk, b) : mix64(mix64(prev, chunk), b)) | 1;
        if (!full || drawn || prev != next) changed = true;
        g_id.block[b] = next;
        g_id.block_seq[b] = ++g_id.seq;
        g_id.touched[b >> 5] = g_id.block_write[b >> 5] = g_id.seq;
    });
    return changed;
}

std::uint64_t bytes_id(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = mix64(0xB17E5ull, n), v;
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        std::memcpy(&v, p + i, 8);
        h = mix64(h, v);
    }
    v = 0;
    std::memcpy(&v, p + i, n - i);
    return mix64(h, v) | 1;
}

// A palette load (`rec` as load_clut builds it: from slot, to slot, cbp, cpsm, csm, csa, 8-bit, cbw, cou, cov), as the load program in gs.wgsl does it.
void id_clut(const std::uint32_t *rec) {
    const std::uint32_t cpsm = rec[3], csm = rec[4], csa = rec[5], entries = rec[6] ? 256u : 16u;
    std::uint64_t h = 0xC1u;
    for (int k = 2; k < 10; ++k) h = mix64(h, rec[k]);
    std::uint32_t f[5];
    fmt_words(cpsm, rec[2], csm ? rec[7] : 1u, f);
    const auto fold = [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        bool drawn = false;
        h = mix64(h, block_id(b, drawn));
    };
    if (csm) for_cells(f, rec[8] * 16, rec[9], rec[8] * 16 + entries - 1, rec[9], fold);
    else if (entries == 256) for_cells(f, 0, 0, 15, 15, fold);
    else for_cells(f, 0, 0, 7, 1, fold);
    h |= 1;
    std::array<std::uint64_t, 32> next = g_id.slot[rec[0] % kClutSlots];
    if (csm)
        for (std::uint32_t g = 0; g < entries / 16; ++g) next[(csa + g) & 31u] = mix64(h, g);
    else if (entries == 256)
        for (std::uint32_t g = 0; g < 16; ++g) next[g] = mix64(h, g);
    else next[csa & 15u] = h;
    g_id.slot[rec[1] % kClutSlots] = next;
}

// The palette groups a set-up's texture reads (convert in gs.wgsl): 0 to 255 for 8-bit indices, the 16 entries at CSA for 4-bit ones.
std::uint64_t palette_id(const std::uint32_t *w) {
    const std::uint32_t psm = w[14];
    const bool eight = psm == 0x13 || psm == 0x1B, four = psm == 0x14 || psm == 0x24 || psm == 0x2C;
    if (!eight && !four) return 0;
    const std::array<std::uint64_t, 32> &s = g_id.slot[w[22] % kClutSlots];
    if (four) return mix64(s[w[17] & 15u], 4);
    std::uint64_t h = 8;
    for (std::uint32_t g = 0; g < 16; ++g) h = mix64(h, s[g]);
    return h;
}

// The folded numbers of the blocks a texture's texels lie in (2^tw x 2^th from its base); false when one of them holds a picture. A texture asked for
// again while none of its pages was written since gives the remembered answer; one that has a page drawn over as a whole since is a picture at once
// (the pages a texture lies in are remembered, they depend only on its base, width, format and size).
struct TexMemo {
    std::uint64_t ident = 0, seq = 0;
    bool picture = false;
    std::vector<std::uint16_t> pages;
};
std::unordered_map<std::uint64_t, TexMemo> g_tex_memo;

bool texture_id(const std::uint32_t *w, std::uint64_t &ident) {
    const std::uint64_t key = mix64(mix64(mix64(w[12], w[13]), w[14]), w[15]);
    auto it = g_tex_memo.find(key);
    if (it != g_tex_memo.end()) {
        const TexMemo &m = it->second;
        bool valid = true;
        for (std::uint16_t p : m.pages) {
            if (g_id.page_drawn[p] && g_id.page_seq[p] > g_id.block_write[p]) return false;  // every block of the page is drawn
            valid = valid && g_id.touched[p] <= m.seq;
        }
        if (valid) {
            ident = m.ident;
            return !m.picture;
        }
    } else {
        if (g_tex_memo.size() >= 4096) g_tex_memo.clear();
        it = g_tex_memo.emplace(key, TexMemo{}).first;
    }
    TexMemo &m = it->second;
    m.pages.clear();
    m.seq = g_id.seq;
    std::uint64_t h = key;
    bool drawn = false;
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    const std::uint32_t *f = w + 25;  // the texture's format words (fmt_words)
    for_cells(f, 0, 0, (1u << tw) - 1, (1u << th) - 1, [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        h = mix64(h, block_id(b, drawn));
        const std::uint16_t p = static_cast<std::uint16_t>(b >> 5);
        if (m.pages.empty() || m.pages.back() != p) m.pages.push_back(p);
    });
    std::sort(m.pages.begin(), m.pages.end());
    m.pages.erase(std::unique(m.pages.begin(), m.pages.end()), m.pages.end());
    m.ident = ident = h;
    m.picture = drawn;
    ++g_dec_count.walks;
    g_dec_count.picture_walks += drawn;
    g_dec_count.cells += (1ull << (tw + th)) * 32 / ((1ull << (f[3] & 15u)) << ((f[3] >> 4) & 15u));
    return !drawn;
}

// The decoded textures kept, and the free space of the kept part (a buddy allocator: a free block of 2^k words at an offset that is a multiple of it).
struct Kept {
    std::uint32_t key[8];
    std::uint64_t pal, ident, used, batch;
    std::uint32_t offset, order;
    bool live;
};
std::vector<Kept> g_kept;
std::vector<std::uint32_t> g_kept_free;
std::unordered_multimap<std::uint64_t, std::uint32_t> g_kept_index;
std::vector<std::uint32_t> g_space[kCachedOrder + 1];
std::uint64_t g_dec_batch = 0;

void key_of(const std::uint32_t *w, std::uint32_t *key) {
    static const int kWords[] = {12, 13, 14, 15, 16, 17, 20};
    for (int k = 0; k < 7; ++k) key[k] = w[kWords[k]];
    key[7] = w[0] & 32768u;  // AEM
}

std::uint64_t kept_hash(const std::uint32_t *key, std::uint64_t pal, std::uint64_t ident) {
    std::uint64_t h = mix64(pal, ident);
    for (int k = 0; k < 8; ++k) h = mix64(h, key[k]);
    return h;
}

void space_free(std::uint32_t offset, std::uint32_t order) {
    while (order < kCachedOrder) {
        std::vector<std::uint32_t> &list = g_space[order];
        const auto buddy = std::find(list.begin(), list.end(), offset ^ (1u << order));
        if (buddy == list.end()) break;
        *buddy = list.back();
        list.pop_back();
        offset &= ~(1u << order);
        ++order;
    }
    g_space[order].push_back(offset);
}

bool space_take(std::uint32_t order, std::uint32_t &offset) {
    std::uint32_t k = order;
    while (k <= kCachedOrder && g_space[k].empty()) ++k;
    if (k > kCachedOrder) return false;
    offset = g_space[k].back();
    g_space[k].pop_back();
    while (k > order) {  // split, keep the lower half
        --k;
        g_space[k].push_back(offset + (1u << k));
    }
    return true;
}

void kept_drop(std::uint32_t i) {
    Kept &e = g_kept[i];
    const auto [first, last] = g_kept_index.equal_range(kept_hash(e.key, e.pal, e.ident));
    for (auto it = first; it != last; ++it)
        if (it->second == i) {
            g_kept_index.erase(it);
            break;
        }
    space_free(e.offset, e.order);
    e.live = false;
    g_kept_free.push_back(i);
}

void dec_reset() {
    g_kept.clear();
    g_kept_free.clear();
    g_kept_index.clear();
    for (auto &list : g_space) list.clear();
    g_space[kCachedOrder].push_back(0);
    g_tex_memo.clear();
    if (g_id.slot.empty()) g_id.slot.assign(kClutSlots, {});
    everything_fresh();
}

// Room for 2^order words: the least recently used textures leave as needed (never one this batch reads; none at all while the frame is captured for
// PS2_GPU_BENCH, whose replays use what was kept before the frame and must find it unchanged).
bool kept_room(std::uint32_t order, std::uint32_t &offset) {
    for (;;) {
        if (space_take(order, offset)) return true;
        if (g_bench.capturing) return false;
        std::uint32_t victim = ~0u;
        for (std::uint32_t i = 0; i < g_kept.size(); ++i) {
            const Kept &e = g_kept[i];
            if (e.live && e.batch != g_dec_batch && (victim == ~0u || e.used < g_kept[victim].used)) victim = i;
        }
        if (victim == ~0u) return false;
        kept_drop(victim);
        ++g_dec_count.evicted;
    }
}

void dec_stat_frame() {
    if (!g_dec_stat || frame_count() % 300 != 0) return;
    const DecStat &c = g_dec_count;
    std::uint64_t live = 0, words = 0;
    for (const Kept &e : g_kept)
        if (e.live) ++live, words += 1ull << e.order;
    std::fprintf(stderr, "[decode-cache] frame %llu, last 300 frames: %llu asked, %llu found (%.1f %%), %llu decoded (%.1f MB), %llu pictures decoded (%.1f MB), %llu evicted, "
                         "%llu refused, %llu read in place; kept %llu (%.1f MB); %llu walks (%llu of pictures), %llu cells\n",
                 static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(c.asked), static_cast<unsigned long long>(c.found),
                 c.asked ? 100.0 * static_cast<double>(c.found) / static_cast<double>(c.asked) : 0.0, static_cast<unsigned long long>(c.decoded),
                 static_cast<double>(c.decoded_words) * 4 / 1e6, static_cast<unsigned long long>(c.pictures), static_cast<double>(c.picture_words) * 4 / 1e6,
                 static_cast<unsigned long long>(c.evicted), static_cast<unsigned long long>(c.refused), static_cast<unsigned long long>(c.in_place), static_cast<unsigned long long>(live),
                 static_cast<double>(words) * 4 / 1e6, static_cast<unsigned long long>(c.walks), static_cast<unsigned long long>(c.picture_walks),
                 static_cast<unsigned long long>(c.cells));
    g_dec_count = DecStat{};
}

// Live .png texture override system (1x & HD 2x/4x/8x, off by default; enabled via PS2_TEX_OVERRIDES=1, PS2_TEX_OVERRIDES=<path>, or PS2_TEX_OVERRIDE_DIR=<path>).
// Maps 64-bit upload content_key -> .png on disk. File metadata (stat) is checked once when a texture is first uploaded to VRAM,
// and optionally every 120 frames at frame end (poll_tex_overrides_frame) when PS2_TEX_HOT_RELOAD=1 is set, never while drawing (plan_decodes).
struct TexCandidateFile {
    std::string png_path;
    std::uint64_t orig_mtime_ns = 0, orig_size = 0;
};

// A replacement picture decoded from its .png away from the drawing (a thread; a scene's pictures took ~10 ms each to decode while the game
// waited): until it is ready the game's own texture is drawn. The decoded words are kept (up to kKeptPngBytes in all) so that the picture can
// go back into the override space without decoding it again after the space was emptied.
struct DecodedPng {
    std::atomic<int> state{0};  // 0 waiting, 1 decoded, 2 failed
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint32_t> words;
    std::string path;                    // the file it was asked for, as it was then (a change on disk is decoded again)
    std::uint64_t size = 0, mtime_sec = 0;
};
struct HoldsPng {
    std::shared_ptr<DecodedPng> png;     // asked of the decoding thread, or decoded and kept
};
struct TexIndexEntry : HoldsPng {
    std::uint32_t orig_w = 0, orig_h = 0;
    std::vector<TexCandidateFile> files;
    std::string active_path;
    std::uint32_t cached_dec = 0xFFFFFFFFu;
    std::uint64_t used = 0;              // the submit (g_submits) a shape was last set up with it
    std::uint64_t disk_mtime_sec = 0, disk_size = 0;
    bool tracked = false;
    bool modified = false;
    bool dirty = false;
    bool said = false;                   // its "loaded" line was printed
};
struct PcsxName {
    std::uint64_t tex = 0, clut = 0;
    std::uint32_t rw = 0, rh = 0, bits = 0;
    bool operator==(const PcsxName &o) const { return tex == o.tex && clut == o.clut && rw == o.rw && rh == o.rh && bits == o.bits; }
};
struct PcsxNameHash {
    std::size_t operator()(const PcsxName &n) const { return static_cast<std::size_t>(mix64(mix64(mix64(n.tex, n.clut), n.rw | (static_cast<std::uint64_t>(n.rh) << 32)), n.bits)); }
};
struct PcsxEntry : HoldsPng {
    std::string path;
    std::uint32_t cached_dec = 0xFFFFFFFFu;
    std::uint64_t used = 0;      // the submit (g_submits) a shape was last set up with it
    std::uint32_t made_for = 0;  // the region's corner (x | y << 16) the picture in png was fitted to
    bool said = false, failed = false;
};
std::unordered_map<PcsxName, PcsxEntry, PcsxNameHash> g_pcsx_index;
// Our own button icons (framework.md 4.4): pictures laid over a texture of the game, found by its PCSX2 hash and format
// (<tex>-<bits>.hd.png and <tex>-<bits>.1x.png in <game dir>/buttons/xbox, or PS2_BUTTON_ICONS). Where a picture's alpha is above 0 it
// replaces the texture (alpha 1 clears the texel). The .hd one goes over the HD pack's picture when there is one, the .1x one over the
// game's own texels: the icons follow the drawing's quality either way. The pictures made with them are kept apart (g_overlay_index).
// any-<bits>.1x.png with any-<bits>.ref.png: for a picture the game draws on several textures with other things over it (Final Fantasy
// X's help pages: one controller, other lines and texts on each page). A texture of that format whose texels are the .ref picture's
// (alpha above 0) for at least half of them gets the icons, and only on the texels that are as in .ref (the page's own lines stay).
// any-<bits>.find.txt instead of .ref.png, so that no texels of the game ship with the release. Lines: "size W H" (the texture), and either
//  - "indices X0 Y0 X1 Y1 HASH": the texture is found by a hash (FNV-1a 64, hex) of its palette indices in that box, and gets the icons
//    wherever the picture's alpha is above 0 (FFX's turn-list boxes: the same indices in every battle, other palettes), or
//  - "area X0 Y0 X1 Y1" (the texels of .ref that count) and the pages to make .ref from the player's own disc the first time it is needed:
//    "lz SECTOR..." (FFX LZ files: 16-byte header, 256-entry palette, W*H indices) or "raw INDICES_BYTE PALETTE_BYTE" (as on the disc).
//    "lz PROGRAM SECTOR..." gives the pages of another version of the disc, used when the disc boots that program (FFX's five
//    European discs, SCES_504.90 to .94: each language has its own help pages, elsewhere on the disc); the line without a name is
//    for every other disc. "SECTOR@DX" (or @DX,DY): on that page the picture is DX texels to the right of where the area has it
//    (FFX's German, Italian and Spanish help pages move the controller to make room for longer labels): the page is read there for
//    the reference, and for such a page the reference and the icons go there too (ButtonOverlay::moved).
//    Palettes are in the GS's CSM1 order. With more than one page each texel is the darkest page's (a clear texel first): the picture
//    without the lines and texts each page draws over it (FFX's help pages).
struct LzPage {
    std::uint32_t sector = 0;
    int dx = 0, dy = 0;  // where the page has the picture, from where the area has it ("SECTOR@DX,DY")
};
struct DiscRef {
    std::uint32_t w = 0, h = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<LzPage> lz;
    std::vector<std::pair<std::string, std::vector<LzPage>>> lz_by_program;  // "lz PROGRAM SECTOR...": the pages on that disc
    std::vector<std::pair<std::uint64_t, std::uint64_t>> raw;
    bool tried = false;
    bool by_indices = false;
    std::uint64_t index_hash = 0;
};
struct ButtonOverlay {
    std::vector<std::uint32_t> hd, lo, ref;
    std::uint32_t hd_w = 0, hd_h = 0, lo_w = 0, lo_h = 0, ref_w = 0, ref_h = 0;
    DiscRef disc;
    std::vector<std::shared_ptr<ButtonOverlay>> moved;  // for pages with the picture elsewhere (DiscRef "SECTOR@DX"): reference and icons moved
    int moved_dx = 0, moved_dy = 0;
};
constexpr int kRefTolerance = 24;  // how far a texel's red, green or blue may be from .ref's (the help pages' palettes differ a little)
bool near_ref(std::uint32_t a, std::uint32_t b) {
    for (int ch = 0; ch < 24; ch += 8)
        if (std::abs(static_cast<int>((a >> ch) & 255u) - static_cast<int>((b >> ch) & 255u)) > kRefTolerance) return false;
    return true;
}
std::unordered_map<std::uint64_t, ButtonOverlay> g_overlays;  // by mix64(tex hash, bits)
std::unordered_map<std::uint32_t, ButtonOverlay> g_any_overlays;  // by bits (any-<bits>)
std::unordered_map<PcsxName, PcsxEntry, PcsxNameHash> g_overlay_index;
std::uint32_t g_overlay_layout = 0;  // the layout (ps2::button_icons) the pictures in g_overlay_index were made for
std::unordered_map<PcsxName, const ButtonOverlay *, PcsxNameHash> g_any_match;  // the textures looked at for an any-<bits> picture
bool g_pcsx_mode = false;
bool g_pcsx_psm[64] = {};
bool g_pcsx_size[16][16] = {};
std::unordered_map<std::uint64_t, std::uint64_t> g_pcsx_tex_hash;  // the texture hash by its content (texture_id), region and TEXA
std::unordered_set<std::uint64_t> g_pcsx_missed;
unsigned g_pcsx_found = 0, g_pcsx_log = 0;
std::string g_pcsx_root;  // the pack's folder (load_pcsx_pack)
std::size_t load_pcsx_pack(std::filesystem::path dir);


std::unordered_map<std::uint64_t, TexIndexEntry> g_tex_index;
std::unordered_map<std::uint64_t, std::uint64_t> g_ident_tex_key;
bool g_tex_size_in_index[11][11] = {};
std::vector<std::uint64_t> g_tracked_tex_keys;
std::uint64_t g_dbp_tex_key[16384] = {};
std::vector<std::uint8_t> g_state_vram_1x;
std::uint32_t g_override_used = 0;
// ---- The HD space (g_override_words words after the kept textures and this submit's pictures in g_decoded) ----
// Pictures go in one after another from where the last one ended (g_override_used) and, at the end of the space, from its start again;
// the pictures they land on are let go (their next use puts them in again, from the decoded picture kept in memory), except one that the
// pending submit draws with: its words must stay until that submit has run (wgpuQueueWriteBuffer runs before it), so the new picture
// goes after it. Until 23/12 the whole space was emptied when it was full and the next pictures were written from its start at once,
// over pictures that shapes set up earlier in the same submit still had to read: Final Fantasy X's flash after a battle in Zanarkand (the
// PCSX2 HD pack at 4x fills the 960 MB in a few minutes of fighting; the player saw it twice at the same spot), and every HD texture on
// screen was uploaded again in the next picture (drops of 50-120 ms). PS2_TEX_RING=0: the old way; PS2_TEX_SPACE_MB=<n>: a smaller space.
void note_override_flush(std::uint32_t words);
struct OverrideSlot {
    std::uint32_t words;
    std::uint32_t *cached;      // the entry's cached_dec
    const std::uint64_t *used;  // the entry's last submit
    int owner;                  // 0 this runtime's packs, 1 a PCSX2 pack, 2 the button icons (g_overlay_index)
};
std::map<std::uint32_t, OverrideSlot> g_override_slots;  // by their place in the HD space
std::uint64_t g_override_let_go = 0, g_override_rounds = 0, g_override_refused = 0;
bool override_slot_live(std::uint32_t at, const OverrideSlot &s) {
    return *s.cached != 0xFFFFFFFFu && (*s.cached & 0x0FFFFFFFu) == kCachedWords + kDecodedWords + at;
}
void override_forget_owner(int owner) {  // before the entries of that kind go (their places are free from then on)
    for (auto it = g_override_slots.begin(); it != g_override_slots.end();) it = it->second.owner == owner ? g_override_slots.erase(it) : std::next(it);
}
// a place for `words` words (the offset in g_decoded); 0xFFFFFFFF when the space has none that the pending submit does not draw with (the
// game's own texture this time; tried again at the next use)
std::uint32_t override_place(std::uint32_t words, std::uint32_t *cached, const std::uint64_t *used, int owner) {
    if (words > g_override_words) return 0xFFFFFFFFu;
    static const bool ring = os::env("PS2_TEX_RING") != "0";
    if (!ring) {
        if (g_override_used + words > g_override_words) {
            note_override_flush(words);
            g_override_used = 0;
            for (auto &kv : g_tex_index) kv.second.cached_dec = 0xFFFFFFFFu;
            for (auto &kv : g_pcsx_index) kv.second.cached_dec = 0xFFFFFFFFu;
            for (auto &kv : g_overlay_index) kv.second.cached_dec = 0xFFFFFFFFu;
        }
        const std::uint32_t at = g_override_used;
        g_override_used += words;
        return kCachedWords + kDecodedWords + at;
    }
    std::uint32_t head = g_override_used;
    for (int tries = 0; tries < 256; ++tries) {
        if (head + words > g_override_words) {  // the end of the space: from its start again
            if (head == g_override_used) {
                ++g_override_rounds;
                if (os::env("PS2_TEX_LOG") == "2" && g_override_rounds <= 200)
                    std::fprintf(stderr, "[gpu] HD space round %llu: from its start again (%llu pictures let go so far)\n", static_cast<unsigned long long>(g_override_rounds),
                                 static_cast<unsigned long long>(g_override_let_go));
            }
            head = 0;
        }
        auto first = g_override_slots.upper_bound(head);
        if (first != g_override_slots.begin()) {
            const auto before = std::prev(first);
            if (before->first + before->second.words > head) first = before;
        }
        bool busy = false;
        std::uint32_t after = head;
        for (auto it = first; it != g_override_slots.end() && it->first < head + words; ++it)
            if (override_slot_live(it->first, it->second) && *it->second.used == g_submits) busy = true, after = it->first + it->second.words;
        if (busy) {  // the pending submit draws with a picture there: past it
            head = after;
            continue;
        }
        while (first != g_override_slots.end() && first->first < head + words) {
            if (override_slot_live(first->first, first->second)) *first->second.cached = 0xFFFFFFFFu, ++g_override_let_go;
            first = g_override_slots.erase(first);
        }
        g_override_slots.emplace(head, OverrideSlot{words, cached, used, owner});
        g_override_used = head + words;
        return kCachedWords + kDecodedWords + head;
    }
    ++g_override_refused;
    return 0xFFFFFFFFu;
}
bool g_tex_overrides_enabled = false;
bool g_tex_override_all = false;
bool g_tex_hot_reload = false;
bool g_tex_dump_enabled = false;
std::string g_tex_dump_dir;
std::unordered_set<std::uint64_t> g_dumped_tex_keys;
std::vector<std::array<std::uint32_t, kClutEntries>> g_dump_clut;

// Canonical Huffman table construction (Huff::build, decode_huff) and RFC 1951 block
// decoding in inflate_rfc1951 are derived from Mark Adler's puff.c / puff.h
// (zlib contrib/puff, version 2.3). This is an altered version, rewritten in C++.
//
// Copyright (C) 2002-2013 Mark Adler, all rights reserved
// version 2.3, 21 Jan 2013
//
// This software is provided 'as-is', without any express or implied
// warranty.  In no event will the author be held liable for any damages
// arising from the use of this software.
//
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
//
// 1. The origin of this software must not be misrepresented; you must not
//    claim that you wrote the original software. If you use this software
//    in a product, an acknowledgment in the product documentation would be
//    appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
//    misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.
//
// Mark Adler    madler@alumni.caltech.edu
bool inflate_rfc1951(const std::uint8_t *src, std::size_t src_len, std::vector<std::uint8_t> &out) {
    std::size_t bit_pos = 0;
    const std::size_t total_bits = src_len * 8;
    const auto read_bits = [&](int n) -> std::uint32_t {
        std::uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            if (bit_pos >= total_bits) return 0;
            v |= static_cast<std::uint32_t>((src[bit_pos >> 3] >> (bit_pos & 7)) & 1u) << i;
            ++bit_pos;
        }
        return v;
    };
    struct Huff {
        std::uint16_t counts[16] = {};
        std::uint16_t symbols[320] = {};
        void build(const std::uint8_t *lengths, int n) {
            std::memset(counts, 0, sizeof counts);
            for (int i = 0; i < n; ++i)
                if (lengths[i] < 16) ++counts[lengths[i]];
            counts[0] = 0;
            std::uint16_t offs[16] = {};
            for (int i = 1; i < 15; ++i) offs[i + 1] = offs[i] + counts[i];
            for (int i = 0; i < n; ++i)
                if (lengths[i]) symbols[offs[lengths[i]]++] = static_cast<std::uint16_t>(i);
        }
    };
    const auto decode_huff = [&](const Huff &h) -> int {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= static_cast<int>(read_bits(1));
            int count = h.counts[len];
            if (code - count < first) return h.symbols[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    };
    static const int kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const int kClOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

    while (bit_pos < total_bits) {
        const std::uint32_t bfinal = read_bits(1);
        const std::uint32_t btype = read_bits(2);
        if (btype == 0) {
            bit_pos = (bit_pos + 7) & ~static_cast<std::size_t>(7);
            if (bit_pos + 32 > total_bits) return false;
            const std::size_t byte_pos = bit_pos >> 3;
            const std::uint16_t len = static_cast<std::uint16_t>(src[byte_pos] | (src[byte_pos + 1] << 8));
            bit_pos += 32;
            if ((bit_pos >> 3) + len > src_len) return false;
            out.insert(out.end(), src + (bit_pos >> 3), src + (bit_pos >> 3) + len);
            bit_pos += static_cast<std::size_t>(len) * 8;
        } else if (btype == 1 || btype == 2) {
            Huff lit_huff, dist_huff;
            if (btype == 1) {
                std::uint8_t lit_lens[288], dist_lens[32];
                for (int i = 0; i < 144; ++i) lit_lens[i] = 8;
                for (int i = 144; i < 256; ++i) lit_lens[i] = 9;
                for (int i = 256; i < 280; ++i) lit_lens[i] = 7;
                for (int i = 280; i < 288; ++i) lit_lens[i] = 8;
                for (int i = 0; i < 32; ++i) dist_lens[i] = 5;
                lit_huff.build(lit_lens, 288);
                dist_huff.build(dist_lens, 32);
            } else {
                const int hlit = static_cast<int>(read_bits(5)) + 257;
                const int hdist = static_cast<int>(read_bits(5)) + 1;
                const int hclen = static_cast<int>(read_bits(4)) + 4;
                std::uint8_t cl_lens[19] = {};
                for (int i = 0; i < hclen; ++i) cl_lens[kClOrder[i]] = static_cast<std::uint8_t>(read_bits(3));
                Huff cl_huff;
                cl_huff.build(cl_lens, 19);
                std::uint8_t lens[320] = {};
                int idx = 0;
                while (idx < hlit + hdist) {
                    const int sym = decode_huff(cl_huff);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lens[idx++] = static_cast<std::uint8_t>(sym);
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        const int rep = static_cast<int>(read_bits(2)) + 3;
                        const std::uint8_t prev = lens[idx - 1];
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = prev;
                    } else if (sym == 17) {
                        const int rep = static_cast<int>(read_bits(3)) + 3;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = 0;
                    } else {
                        const int rep = static_cast<int>(read_bits(7)) + 11;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = 0;
                    }
                }
                lit_huff.build(lens, hlit);
                dist_huff.build(lens + hlit, hdist);
            }
            for (;;) {
                const int sym = decode_huff(lit_huff);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back(static_cast<std::uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int li = sym - 257;
                    if (li >= 29) return false;
                    const int length = kLenBase[li] + static_cast<int>(read_bits(kLenExtra[li]));
                    const int di = decode_huff(dist_huff);
                    if (di < 0 || di >= 30) return false;
                    const std::size_t dist = static_cast<std::size_t>(kDistBase[di] + read_bits(kDistExtra[di]));
                    if (dist == 0 || dist > out.size()) return false;
                    for (int k = 0; k < length; ++k) out.push_back(out[out.size() - dist]);
                }
            }
        } else {
            return false;
        }
        if (bfinal) break;
    }
    return true;
}

bool decode_png_rgba_ps2(const std::string &path, std::uint32_t &out_w, std::uint32_t &out_h, std::vector<std::uint32_t> &out_words, bool raw_alpha = false) {
    std::ifstream f(os::path(path), std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto sz = f.tellg();
    if (sz < 33 || sz > 64 * 1024 * 1024) return false;
    std::vector<std::uint8_t> data(static_cast<std::size_t>(sz));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char *>(data.data()), sz)) return false;
    static const std::uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (std::memcmp(data.data(), kSig, 8) != 0) return false;

    const auto be32 = [](const std::uint8_t *p) -> std::uint32_t {
        return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
               (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
    };
    std::uint32_t w = 0, h = 0;
    std::uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    std::vector<std::uint8_t> idat, plte, trns;
    std::size_t pos = 8;
    while (pos + 12 <= data.size()) {
        const std::uint32_t clen = be32(data.data() + pos);
        const char *ctype = reinterpret_cast<const char *>(data.data() + pos + 4);
        const std::uint8_t *cdata = data.data() + pos + 8;
        if (pos + 12 + clen > data.size()) break;
        if (std::memcmp(ctype, "IHDR", 4) == 0 && clen >= 13) {
            w = be32(cdata);
            h = be32(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            interlace = cdata[12];
        } else if (std::memcmp(ctype, "PLTE", 4) == 0) {
            plte.assign(cdata, cdata + clen);
        } else if (std::memcmp(ctype, "tRNS", 4) == 0) {
            trns.assign(cdata, cdata + clen);
        } else if (std::memcmp(ctype, "IDAT", 4) == 0) {
            idat.insert(idat.end(), cdata, cdata + clen);
        } else if (std::memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + clen;
    }
    if (!w || !h || bit_depth != 8 || interlace != 0 || idat.size() < 6) return false;
    const std::size_t bpp = (color_type == 6) ? 4 : (color_type == 2) ? 3 : (color_type == 4) ? 2 : (color_type == 0 || color_type == 3) ? 1 : 0;
    if (!bpp) return false;
    const std::size_t z_start = (idat[0] & 0x0Fu) == 8 && (idat[1] & 0x20u) ? 6 : 2;
    if (idat.size() <= z_start + 4) return false;
    std::vector<std::uint8_t> raw;
    const std::size_t stride = static_cast<std::size_t>(w) * bpp;
    raw.reserve(static_cast<std::size_t>(h) * (1 + stride));
    if (!inflate_rfc1951(idat.data() + z_start, idat.size() - z_start - 4, raw)) return false;
    if (raw.size() < static_cast<std::size_t>(h) * (1 + stride)) return false;

    std::vector<std::uint8_t> recon(static_cast<std::size_t>(h) * stride, 0);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t ftype = raw[static_cast<std::size_t>(y) * (1 + stride)];
        const std::uint8_t *src_row = raw.data() + static_cast<std::size_t>(y) * (1 + stride) + 1;
        std::uint8_t *dst_row = recon.data() + static_cast<std::size_t>(y) * stride;
        const std::uint8_t *up_row = y > 0 ? (dst_row - stride) : nullptr;
        for (std::size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? dst_row[i - bpp] : 0;
            const int b = up_row ? up_row[i] : 0;
            const int c = (up_row && i >= bpp) ? up_row[i - bpp] : 0;
            int pred = 0;
            if (ftype == 1) pred = a;
            else if (ftype == 2) pred = b;
            else if (ftype == 3) pred = (a + b) >> 1;
            else if (ftype == 4) {
                const int p = a + b - c;
                const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                pred = (pa <= pb && pa <= pc) ? a : (pb <= pc) ? b : c;
            }
            dst_row[i] = static_cast<std::uint8_t>((src_row[i] + pred) & 0xFF);
        }
    }
    out_w = w;
    out_h = h;
    out_words.resize(static_cast<std::size_t>(w) * h);
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
        std::uint8_t r = 0, g = 0, b = 0, a = 255;
        if (color_type == 6) {
            r = recon[i * 4]; g = recon[i * 4 + 1]; b = recon[i * 4 + 2]; a = recon[i * 4 + 3];
        } else if (color_type == 2) {
            r = recon[i * 3]; g = recon[i * 3 + 1]; b = recon[i * 3 + 2];
        } else if (color_type == 3) {
            const std::size_t idx = recon[i];
            if (idx * 3 + 2 < plte.size()) {
                r = plte[idx * 3]; g = plte[idx * 3 + 1]; b = plte[idx * 3 + 2];
            }
            if (idx < trns.size()) a = trns[idx];
        } else if (color_type == 4) {
            r = g = b = recon[i * 2]; a = recon[i * 2 + 1];
        } else {
            r = g = b = recon[i];
        }
        const std::uint32_t ps2_a = raw_alpha ? a : (static_cast<std::uint32_t>(a) * 128u + 127u) / 255u;
        out_words[i] = static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
                       (static_cast<std::uint32_t>(b) << 16) | (ps2_a << 24);
    }
    return true;
}

bool write_png_rgba(const std::string &path, std::uint32_t w, std::uint32_t h, const std::uint8_t *rgba) {
    if (!w || !h || !rgba) return false;
    const auto crc32_step = [](std::uint32_t crc, const std::uint8_t *buf, std::size_t len) {
        for (std::size_t i = 0; i < len; ++i) {
            crc ^= buf[i];
            for (int k = 0; k < 8; ++k) crc = (crc >> 1u) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
        return crc;
    };
    const auto put_be32 = [](std::vector<std::uint8_t> &out, std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v >> 24));
        out.push_back(static_cast<std::uint8_t>(v >> 16));
        out.push_back(static_cast<std::uint8_t>(v >> 8));
        out.push_back(static_cast<std::uint8_t>(v));
    };
    const auto put_chunk = [&](std::vector<std::uint8_t> &out, const char type[4], const std::uint8_t *data, std::size_t len) {
        put_be32(out, static_cast<std::uint32_t>(len));
        const auto *tbytes = reinterpret_cast<const std::uint8_t *>(type);
        out.insert(out.end(), tbytes, tbytes + 4);
        if (len) out.insert(out.end(), data, data + len);
        std::uint32_t crc = crc32_step(0xFFFFFFFFu, tbytes, 4);
        if (len) crc = crc32_step(crc, data, len);
        put_be32(out, ~crc);
    };

    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(h) * (1 + stride), 0);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t *src = rgba + static_cast<std::size_t>(y) * stride;
        const std::uint8_t *up = y > 0 ? (src - stride) : nullptr;
        std::uint8_t *dst = &raw[static_cast<std::size_t>(y) * (1 + stride)];
        std::uint64_t score1 = 0, score2 = 0;
        for (std::size_t i = 0; i < stride; ++i) {
            const std::uint8_t a = i >= 4 ? src[i - 4] : 0;
            const std::uint8_t b = up ? up[i] : 0;
            score1 += static_cast<std::uint32_t>(std::abs(static_cast<std::int8_t>(src[i] - a)));
            score2 += static_cast<std::uint32_t>(std::abs(static_cast<std::int8_t>(src[i] - b)));
        }
        if (score1 <= score2) {
            dst[0] = 1;
            for (std::size_t i = 0; i < stride; ++i) dst[1 + i] = static_cast<std::uint8_t>(src[i] - (i >= 4 ? src[i - 4] : 0));
        } else {
            dst[0] = 2;
            for (std::size_t i = 0; i < stride; ++i) dst[1 + i] = static_cast<std::uint8_t>(src[i] - (up ? up[i] : 0));
        }
    }

    std::uint32_t s1 = 1, s2 = 0;
    for (std::uint8_t b : raw) {
        s1 = (s1 + b) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }

    std::vector<std::uint8_t> zstream;
    zstream.reserve(raw.size() / 2 + 64);
    zstream.push_back(0x78);
    zstream.push_back(0x01);

    std::uint64_t bit_buf = 0;
    int bit_cnt = 0;
    const auto put_bits = [&](std::uint32_t val, int nbits) {
        bit_buf |= (static_cast<std::uint64_t>(val) << bit_cnt);
        bit_cnt += nbits;
        while (bit_cnt >= 8) {
            zstream.push_back(static_cast<std::uint8_t>(bit_buf & 0xFFu));
            bit_buf >>= 8;
            bit_cnt -= 8;
        }
    };
    const auto put_huff = [&](std::uint32_t code_msb, int nbits) {
        std::uint32_t rev = 0;
        for (int i = 0; i < nbits; ++i) rev = (rev << 1u) | ((code_msb >> i) & 1u);
        put_bits(rev, nbits);
    };
    const auto put_lit = [&](int sym) {
        if (sym <= 143) put_huff(0x30u + static_cast<std::uint32_t>(sym), 8);
        else if (sym <= 255) put_huff(0x190u + static_cast<std::uint32_t>(sym - 144), 9);
        else if (sym <= 279) put_huff(static_cast<std::uint32_t>(sym - 256), 7);
        else put_huff(0xC0u + static_cast<std::uint32_t>(sym - 280), 8);
    };
    static const int kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

    put_bits(1, 1);  // BFINAL = 1
    put_bits(1, 2);  // BTYPE = 01 (Fixed Huffman)
    std::array<std::int32_t, 4096> head;
    head.fill(-1);
    const auto hash3 = [&](std::size_t p) -> std::uint32_t {
        const std::uint32_t v = static_cast<std::uint32_t>(raw[p]) | (static_cast<std::uint32_t>(raw[p + 1]) << 8) | (static_cast<std::uint32_t>(raw[p + 2]) << 16);
        return (v * 0x1E35A7BDu) >> 20;
    };
    std::size_t pos = 0;
    while (pos < raw.size()) {
        int best_len = 0;
        std::size_t best_dist = 0;
        if (pos + 3 <= raw.size()) {
            const std::uint32_t h3 = hash3(pos);
            const std::int32_t prev = head[h3];
            head[h3] = static_cast<std::int32_t>(pos);
            if (prev >= 0 && pos - static_cast<std::size_t>(prev) <= 32768) {
                const std::size_t mpos = static_cast<std::size_t>(prev);
                const std::size_t max_l = std::min<std::size_t>(258, raw.size() - pos);
                std::size_t l = 0;
                while (l < max_l && raw[mpos + l] == raw[pos + l]) ++l;
                if (l >= 3) {
                    best_len = static_cast<int>(l);
                    best_dist = pos - mpos;
                }
            }
        }
        if (best_len >= 3) {
            int li = 28;
            while (li > 0 && best_len < kLenBase[li]) --li;
            put_lit(257 + li);
            if (kLenExtra[li]) put_bits(static_cast<std::uint32_t>(best_len - kLenBase[li]), kLenExtra[li]);
            int di = 29;
            while (di > 0 && static_cast<int>(best_dist) < kDistBase[di]) --di;
            put_huff(static_cast<std::uint32_t>(di), 5);
            if (kDistExtra[di]) put_bits(static_cast<std::uint32_t>(static_cast<int>(best_dist) - kDistBase[di]), kDistExtra[di]);
            for (int step = 1; step < best_len; ++step) {
                if (pos + step + 3 <= raw.size()) head[hash3(pos + step)] = static_cast<std::int32_t>(pos + step);
            }
            pos += static_cast<std::size_t>(best_len);
        } else {
            put_lit(raw[pos]);
            ++pos;
        }
    }
    put_lit(256);
    if (bit_cnt > 0) zstream.push_back(static_cast<std::uint8_t>(bit_buf & 0xFFu));
    put_be32(zstream, (s2 << 16) | s1);

    std::vector<std::uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    const std::uint8_t ihdr[13] = {
        static_cast<std::uint8_t>(w >> 24), static_cast<std::uint8_t>(w >> 16), static_cast<std::uint8_t>(w >> 8), static_cast<std::uint8_t>(w),
        static_cast<std::uint8_t>(h >> 24), static_cast<std::uint8_t>(h >> 16), static_cast<std::uint8_t>(h >> 8), static_cast<std::uint8_t>(h),
        8, 6, 0, 0, 0
    };
    put_chunk(png, "IHDR", ihdr, sizeof ihdr);
    put_chunk(png, "IDAT", zstream.data(), zstream.size());
    put_chunk(png, "IEND", nullptr, 0);

    std::FILE *f = os::open(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
    std::fclose(f);
    return ok;
}

// A .dds picture (PCSX2 texture packs): BC1 / BC2 / BC3 (DXT1/3/5, also with the DX10 header) or 32-bit RGBA / BGRA, the first level only.
// The words are r | g << 8 | b << 16 | a << 24 with the alpha as stored (PCSX2 packs keep the GS's: 0x80 is opaque).
bool decode_dds_rgba(const std::string &path, std::uint32_t &out_w, std::uint32_t &out_h, std::vector<std::uint32_t> &out_words) {
    std::ifstream f(os::path(path), std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto sz = f.tellg();
    if (sz < 128 || sz > 512ll * 1024 * 1024) return false;
    std::vector<std::uint8_t> d(static_cast<std::size_t>(sz));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char *>(d.data()), sz)) return false;
    const auto le32 = [&](std::size_t at) { std::uint32_t v; std::memcpy(&v, d.data() + at, 4); return v; };
    if (std::memcmp(d.data(), "DDS ", 4) != 0) return false;
    const std::uint32_t h = le32(12), w = le32(16), pf_flags = le32(80), fourcc = le32(84), rgb_bits = le32(88);
    const std::uint32_t rmask = le32(92), gmask = le32(96), bmask = le32(100), amask = le32(104);
    if (!w || !h || w > 16384 || h > 16384) return false;
    std::size_t at = 128;
    int kind = 0;  // 1 BC1, 2 BC2, 3 BC3, 4 32-bit
    const auto cc = [](const char *s) { return static_cast<std::uint32_t>(s[0]) | (s[1] << 8) | (s[2] << 16) | (static_cast<std::uint32_t>(s[3]) << 24); };
    if (pf_flags & 4u) {
        if (fourcc == cc("DXT1")) kind = 1;
        else if (fourcc == cc("DXT2") || fourcc == cc("DXT3")) kind = 2;
        else if (fourcc == cc("DXT4") || fourcc == cc("DXT5")) kind = 3;
        else if (fourcc == cc("DX10")) {
            if (d.size() < 148) return false;
            const std::uint32_t fmt = le32(128);
            at = 148;
            if (fmt == 70 || fmt == 71 || fmt == 72) kind = 1;
            else if (fmt == 73 || fmt == 74 || fmt == 75) kind = 2;
            else if (fmt == 76 || fmt == 77 || fmt == 78) kind = 3;
            else if (fmt == 27 || fmt == 28 || fmt == 29) kind = 4;
            else if (fmt == 87 || fmt == 88 || fmt == 90 || fmt == 91) kind = 5;  // BGRA
        }
    } else if ((pf_flags & 0x40u) && rgb_bits == 32) {
        kind = rmask == 0x00FF0000u ? 5 : 4;
        if ((pf_flags & 1u) == 0 || amask == 0) kind += 10;  // no alpha: opaque (0x80)
        (void)gmask, (void)bmask;
    }
    if (!kind) return false;
    out_w = w, out_h = h;
    out_words.assign(static_cast<std::size_t>(w) * h, 0);
    const std::uint8_t *p = d.data() + at, *end = d.data() + d.size();
    if (kind >= 4) {
        const bool bgra = kind == 5 || kind == 15, opaque = kind >= 14;
        if (static_cast<std::size_t>(end - p) < static_cast<std::size_t>(w) * h * 4) return false;
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i, p += 4) {
            const std::uint32_t r = bgra ? p[2] : p[0], g = p[1], b = bgra ? p[0] : p[2], a = opaque ? 0x80u : p[3];
            out_words[i] = r | (g << 8) | (b << 16) | (a << 24);
        }
        return true;
    }
    const std::uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, bsize = kind == 1 ? 8u : 16u;
    if (static_cast<std::size_t>(end - p) < static_cast<std::size_t>(bw) * bh * bsize) return false;
    for (std::uint32_t by = 0; by < bh; ++by)
        for (std::uint32_t bx = 0; bx < bw; ++bx, p += bsize) {
            std::uint32_t alpha[16];
            const std::uint8_t *c = p + (kind == 1 ? 0 : 8);
            if (kind == 2) {
                for (int k = 0; k < 16; ++k) alpha[k] = ((p[k / 2] >> ((k & 1) * 4)) & 15u) * 17u;
            } else if (kind == 3) {
                const std::uint32_t a0 = p[0], a1 = p[1];
                std::uint32_t pal[8] = {a0, a1};
                if (a0 > a1)
                    for (int k = 2; k < 8; ++k) pal[k] = ((8 - k) * a0 + (k - 1) * a1) / 7;
                else {
                    for (int k = 2; k < 6; ++k) pal[k] = ((6 - k) * a0 + (k - 1) * a1) / 5;
                    pal[6] = 0, pal[7] = 255;
                }
                std::uint64_t bits = 0;
                for (int k = 0; k < 6; ++k) bits |= static_cast<std::uint64_t>(p[2 + k]) << (8 * k);
                for (int k = 0; k < 16; ++k) alpha[k] = pal[(bits >> (3 * k)) & 7u];
            }
            const std::uint32_t c0 = c[0] | (c[1] << 8), c1 = c[2] | (c[3] << 8);
            const auto rgb = [](std::uint32_t v, std::uint32_t &r, std::uint32_t &g, std::uint32_t &b) {
                r = ((v >> 11) & 31u) * 255u / 31u, g = ((v >> 5) & 63u) * 255u / 63u, b = (v & 31u) * 255u / 31u;
            };
            std::uint32_t r[4], g[4], b[4], a3 = 255;
            rgb(c0, r[0], g[0], b[0]);
            rgb(c1, r[1], g[1], b[1]);
            if (c0 > c1 || kind != 1) {
                r[2] = (2 * r[0] + r[1]) / 3, g[2] = (2 * g[0] + g[1]) / 3, b[2] = (2 * b[0] + b[1]) / 3;
                r[3] = (r[0] + 2 * r[1]) / 3, g[3] = (g[0] + 2 * g[1]) / 3, b[3] = (b[0] + 2 * b[1]) / 3;
            } else {
                r[2] = (r[0] + r[1]) / 2, g[2] = (g[0] + g[1]) / 2, b[2] = (b[0] + b[1]) / 2;
                r[3] = g[3] = b[3] = 0, a3 = 0;
            }
            const std::uint32_t idx = c[4] | (c[5] << 8) | (c[6] << 16) | (static_cast<std::uint32_t>(c[7]) << 24);
            for (int k = 0; k < 16; ++k) {
                const std::uint32_t x = bx * 4 + (k & 3), y = by * 4 + (k >> 2);
                if (x >= w || y >= h) continue;
                const std::uint32_t i = (idx >> (2 * k)) & 3u;
                // BC1 has no alpha of its own: opaque is 0x80 for the GS (its transparent colour 3 is 0)
                const std::uint32_t a = kind == 1 ? (i == 3 && a3 == 0 ? 0u : 0x80u) : alpha[k];
                out_words[static_cast<std::size_t>(y) * w + x] = r[i] | (g[i] << 8) | (b[i] << 16) | (a << 24);
            }
        }
    return true;
}

std::uint32_t loc_at_1x(const std::uint32_t *f, std::uint32_t x, std::uint32_t y, std::uint32_t &shift, std::uint32_t &mask) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, amask = (f[3] >> 8) & 3u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit);
    shift = (f[3] >> 11u) + (a & amask) * 8u + (n & nbit) * 4u;
    mask = f[4];
    return (a & 0x3FFFFFu) >> 2u;
}

std::uint32_t read_pixel_1x(const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    std::uint32_t shift = 0, mask = 0;
    const std::uint32_t w = loc_at_1x(f, x, y, shift, mask);
    std::uint32_t word = 0;
    std::memcpy(&word, &g_state_vram_1x[w * 4], 4);
    return (word >> shift) & mask;
}

void write_pixel_1x(const std::uint32_t *f, std::uint32_t x, std::uint32_t y, std::uint32_t val) {
    std::uint32_t shift = 0, mask = 0;
    const std::uint32_t w = loc_at_1x(f, x, y, shift, mask);
    if (mask == 0xFFFFFFFFu) {
        std::memcpy(&g_state_vram_1x[w * 4], &val, 4);
        return;
    }
    std::uint32_t word = 0;
    std::memcpy(&word, &g_state_vram_1x[w * 4], 4);
    word = (word & ~(mask << shift)) | ((val & mask) << shift);
    std::memcpy(&g_state_vram_1x[w * 4], &word, 4);
}

std::uint32_t expand16_1x(std::uint32_t c, const std::uint32_t *w) {
    const std::uint32_t r = (c & 0x1Fu) << 3u;
    const std::uint32_t g = ((c >> 5u) & 0x1Fu) << 3u;
    const std::uint32_t b = ((c >> 10u) & 0x1Fu) << 3u;
    const std::uint32_t ta0 = w[20] & 0xFFu, ta1 = (w[20] >> 8u) & 0xFFu;
    std::uint32_t a = ta0;
    if (c & 0x8000u) a = ta1;
    else if ((w[0] & 32768u) && (c & 0x7FFFu) == 0u) a = 0u;
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

std::uint32_t convert_texel_1x(const std::uint32_t *w, std::uint32_t raw) {
    const std::uint32_t tpsm = w[14], cpsm = w[16], csa = w[17], clut_slot = w[22] % kClutSlots;
    switch (tpsm) {
    case 0x00u:
    case 0x30u:
        return raw;
    case 0x01u:
    case 0x31u: {
        std::uint32_t a = w[20] & 0xFFu;
        if ((w[0] & 32768u) && (raw & 0xFFFFFFu) == 0u) a = 0u;
        return (raw & 0xFFFFFFu) | (a << 24u);
    }
    case 0x02u:
    case 0x0Au:
    case 0x32u:
    case 0x3Au:
        return expand16_1x(raw, w);
    case 0x13u:
    case 0x1Bu: {
        const std::uint32_t e = g_dump_clut[clut_slot][raw & 255u];
        return (cpsm == PSMCT32 || cpsm == PSMCT24) ? e : expand16_1x(e, w);
    }
    case 0x14u:
    case 0x24u:
    case 0x2Cu: {
        const std::uint32_t e = g_dump_clut[clut_slot][((csa & 15u) * 16u + (raw & 15u)) & 511u];
        return (cpsm == PSMCT32 || cpsm == PSMCT24) ? e : expand16_1x(e, w);
    }
    default:
        return raw;
    }
}

void check_tex_entry_stat(TexIndexEntry &e) {
    for (const TexCandidateFile &cf : e.files) {
#if defined(_WIN32)
        struct _stat64 st = {};
        if (::_wstat64(os::path(cf.png_path).c_str(), &st) != 0) continue;
#else
        struct stat st = {};
        if (::stat(cf.png_path.c_str(), &st) != 0) continue;
#endif
        const auto cur_size = static_cast<std::uint64_t>(st.st_size);
        const auto cur_mtime_sec = static_cast<std::uint64_t>(st.st_mtime);
#if defined(__linux__)
        const std::uint64_t cur_mtime_ns = static_cast<std::uint64_t>(st.st_mtim.tv_sec) * 1000000000ULL + static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
        const bool mod = g_tex_override_all || cur_size != cf.orig_size || cur_mtime_ns != cf.orig_mtime_ns;
#else
        const bool mod = g_tex_override_all || cur_size != cf.orig_size || cur_mtime_sec != (cf.orig_mtime_ns / 1000000000ULL);
#endif
        if (mod) {
            e.modified = true;
            if (e.cached_dec == 0xFFFFFFFFu || e.active_path != cf.png_path || e.disk_size != cur_size || e.disk_mtime_sec != cur_mtime_sec) {
                e.active_path = cf.png_path;
                e.disk_size = cur_size;
                e.disk_mtime_sec = cur_mtime_sec;
                e.dirty = true;
            }
            return;
        }
    }
    e.modified = false;
}

void note_tex_size_in_index(std::uint32_t w, std::uint32_t h) {
    for (std::uint32_t tw = 0; tw <= 10; ++tw)
        if ((1u << tw) == w)
            for (std::uint32_t th = 0; th <= 10; ++th)
                if ((1u << th) == h) g_tex_size_in_index[tw][th] = true;
}

void track_tex_key(std::uint64_t key) {
    if (!g_tex_overrides_enabled || !key || key == 1ull) return;
    auto it = g_tex_index.find(key);
    if (it == g_tex_index.end()) return;
    TexIndexEntry &e = it->second;
    if (!e.tracked) {
        e.tracked = true;
        g_tracked_tex_keys.push_back(key);
        check_tex_entry_stat(e);
    }
}

void note_tex_upload_key(std::uint32_t dbp, std::uint64_t key) {
    g_dbp_tex_key[dbp & 0x3FFFu] = key;
    track_tex_key(key);
}

void poll_tex_overrides_frame() {
    if (!g_tex_overrides_enabled || !g_tex_hot_reload || g_tracked_tex_keys.empty() || frame_count() % 120 != 0) return;
    for (std::uint64_t key : g_tracked_tex_keys) {
        auto it = g_tex_index.find(key);
        if (it != g_tex_index.end()) check_tex_entry_stat(it->second);
    }
}

void load_tex_index_file(const std::filesystem::path &tsv_path) {
    std::ifstream f(tsv_path);
    if (!f) return;
    const std::filesystem::path base_dir = tsv_path.parent_path();
    std::string line;
    std::size_t count = 0;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        unsigned long long key = 0, mtime_ns = 0, fsize = 0;
        unsigned int w = 0, h = 0;
        char rel_buf[1024] = {};
        if (std::sscanf(line.c_str(), "%llx\t%u\t%u\t%llu\t%llu\t%1023[^\r\n]", &key, &w, &h, &mtime_ns, &fsize, rel_buf) == 6) {
            TexIndexEntry &e = g_tex_index[static_cast<std::uint64_t>(key)];
            e.orig_w = w;
            e.orig_h = h;
            e.files.push_back({os::utf8(base_dir / os::path(rel_buf)), mtime_ns, fsize});
            if (e.active_path.empty()) e.active_path = e.files.back().png_path;
            note_tex_size_in_index(w, h);
            ++count;
        }
    }
    if (count > 0) {
        g_tex_overrides_enabled = true;
        if (g_state_vram_1x.size() < kMemorySize) g_state_vram_1x.assign(kMemorySize, 0);
        if (g_dump_clut.size() < kClutSlots) g_dump_clut.assign(kClutSlots, {});
        std::fprintf(stderr, "[gpu] indexed %zu moddable textures from %s (live 1x/HD .png overrides active)\n", count, os::utf8(tsv_path).c_str());
    }
}

void init_tex_overrides() {
    g_tex_index.clear();
    g_ident_tex_key.clear();
    std::memset(g_tex_size_in_index, 0, sizeof g_tex_size_in_index);
    g_tracked_tex_keys.clear();
    g_override_used = 0;
    g_override_slots.clear();
    g_tex_overrides_enabled = false;
    g_pcsx_mode = false;
    g_pcsx_index.clear();
    g_pcsx_tex_hash.clear();
    g_tex_override_all = os::env("PS2_TEX_OVERRIDE_ALL") == "1";
    g_tex_hot_reload = os::env("PS2_TEX_HOT_RELOAD") == "1";
    g_tex_dump_enabled = false;
    g_tex_dump_dir.clear();
    g_dumped_tex_keys.clear();

    const std::string dump_opt = os::env("PS2_TEX_DUMP");
    if (!dump_opt.empty() && dump_opt != "0") {
        g_tex_dump_enabled = true;
        g_tex_dump_dir = (dump_opt == "1") ? "tex_dump" : dump_opt;
        std::error_code ec;
        const std::filesystem::path dump_p = os::path(g_tex_dump_dir);
        std::filesystem::create_directories(dump_p, ec);
        g_state_vram_1x.assign(kMemorySize, 0);
        g_dump_clut.assign(kClutSlots, {});
        const std::filesystem::path dump_tsv = dump_p / "textures_index.tsv";
        if (std::filesystem::is_regular_file(dump_tsv, ec)) {
            std::ifstream tf(dump_tsv);
            std::string line;
            while (std::getline(tf, line)) {
                if (line.empty() || line[0] == '#') continue;
                unsigned long long k = 0;
                if (std::sscanf(line.c_str(), "%llx", &k) == 1 && k != 0) g_dumped_tex_keys.insert(static_cast<std::uint64_t>(k));
            }
        }
        std::fprintf(stderr, "[gpu] texture dump enabled: writing drawn textures to %s (%zu already indexed)\n", os::utf8(dump_p).c_str(), g_dumped_tex_keys.size());
    }

    std::string opt = os::env("PS2_TEX_OVERRIDES");
    const std::string opt_dir = os::env("PS2_TEX_OVERRIDE_DIR");
    if (!opt_dir.empty() && opt_dir != "0") opt = opt_dir;
    if (opt.empty() || opt == "0") return;

    if (opt != "1") {
        std::filesystem::path p = os::path(opt);
        std::error_code ec;
        const bool folder = std::filesystem::is_directory(p, ec);
        if (folder) p /= "textures_index.tsv";
        if (std::filesystem::is_regular_file(p, ec)) {
            load_tex_index_file(p);
            return;
        }
        if (folder && load_pcsx_pack(os::path(opt))) return;
        if (g_tex_dump_enabled) {
            g_tex_overrides_enabled = true;
            return;
        }
    }
    for (const char *cand : {"assets_unpacked/textures_index.tsv", "mods/textures_index.tsv", "../assets_unpacked/textures_index.tsv"}) {
        std::error_code ec;
        const std::filesystem::path p = os::path(cand);
        if (std::filesystem::is_regular_file(p, ec)) {
            load_tex_index_file(p);
            return;
        }
    }
    for (const char *games_root : {"games", "../games"}) {
        std::error_code ec;
        const std::filesystem::path root_p = os::path(games_root);
        if (!std::filesystem::is_directory(root_p, ec)) continue;
        for (const auto &entry : std::filesystem::directory_iterator(root_p, ec)) {
            if (!entry.is_directory(ec)) continue;
            const auto tsv = entry.path() / "assets_unpacked" / "textures_index.tsv";
            if (std::filesystem::is_regular_file(tsv, ec)) {
                load_tex_index_file(tsv);
            } else {
                const auto unpacked = entry.path() / "assets_unpacked";
                if (std::filesystem::is_directory(unpacked, ec)) {
                    for (const auto &sub : std::filesystem::directory_iterator(unpacked, ec)) {
                        const auto sub_tsv = sub.path() / "textures_index.tsv";
                        if (std::filesystem::is_regular_file(sub_tsv, ec)) load_tex_index_file(sub_tsv);
                    }
                }
            }
        }
        if (g_tex_overrides_enabled) return;
    }
    if (g_tex_dump_enabled) g_tex_overrides_enabled = true;
}

std::uint64_t recover_state_vram_tex_key(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    if (g_state_vram_1x.size() < kMemorySize || g_swizzle.empty() || base_w > 1024 || base_h > 1024) return 1ull;
    const std::uint32_t psm = w[14];
    const std::uint32_t *f = w + 25;
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t mask_x = (1u << pws) - 1u, mask_y = (1u << phs) - 1u;
    const std::uint32_t f0 = f[0], f1 = f[1], f2 = f[2];
    const std::uint8_t *vram = g_state_vram_1x.data();
    const std::uint32_t *swz = g_swizzle.data();
    static thread_local std::vector<std::uint8_t> unswiz;
    if (psm == PSMT8) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h);
        for (std::uint32_t y = 0; y < base_h; ++y) {
            const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
            const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
            std::uint8_t *dst = unswiz.data() + static_cast<std::size_t>(y) * base_w;
            std::uint32_t x = 0;
            for (; x + 4 <= base_w; x += 4) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                dst[x + 0] = vram[a + 0];
                dst[x + 1] = vram[a + 4];
                dst[x + 2] = vram[a + 16];
                dst[x + 3] = vram[a + 20];
            }
            for (; x < base_w; ++x) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                dst[x] = vram[a];
            }
        }
    } else if (psm == PSMT8H) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h);
        for (std::uint32_t y = 0; y < base_h; ++y) {
            const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
            const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
            std::uint8_t *dst = unswiz.data() + static_cast<std::size_t>(y) * base_w;
            for (std::uint32_t x = 0; x < base_w; ++x) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                dst[x] = vram[a + 3u];
            }
        }
    } else if (psm == PSMT4 || psm == PSMT4HL || psm == PSMT4HH) {
        unswiz.assign((static_cast<std::size_t>(base_w) * base_h) / 2, 0);
        for (std::uint32_t y = 0; y < base_h; ++y) {
            const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
            const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
            for (std::uint32_t x = 0; x < base_w; ++x) {
                const std::uint32_t n = swz_row[x & mask_x];
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + (n >> nbit)) & (kMemorySize - 1u);
                std::uint8_t nib = 0;
                if (psm == PSMT4) {
                    const std::uint8_t b = vram[a];
                    nib = (n & 1u) ? (b >> 4) : (b & 0xFu);
                } else {
                    const std::uint8_t b = vram[(a & ~3u) + 3u];
                    nib = (psm == PSMT4HH) ? (b >> 4) : (b & 0xFu);
                }
                const std::size_t idx = static_cast<std::size_t>(y) * base_w + x;
                if (idx & 1u) unswiz[idx >> 1] |= static_cast<std::uint8_t>(nib << 4);
                else unswiz[idx >> 1] = nib;
            }
        }
    } else if (psm == PSMCT32) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h * 4);
        for (std::uint32_t y = 0; y < base_h; ++y) {
            const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
            const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
            std::uint8_t *dst = unswiz.data() + static_cast<std::size_t>(y) * base_w * 4;
            std::uint32_t x = 0;
            for (; x + 8 <= base_w; x += 8) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                std::memcpy(dst + x * 4 + 0, vram + a + 0, 8);
                std::memcpy(dst + x * 4 + 8, vram + a + 16, 8);
                std::memcpy(dst + x * 4 + 16, vram + a + 32, 8);
                std::memcpy(dst + x * 4 + 24, vram + a + 48, 8);
            }
            for (; x < base_w; ++x) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                std::memcpy(dst + x * 4, vram + a, 4);
            }
        }
    } else if (psm == PSMCT24) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h * 4);
        for (std::uint32_t y = 0; y < base_h; ++y) {
            const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
            const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
            std::uint8_t *dst = unswiz.data() + static_cast<std::size_t>(y) * base_w * 4;
            for (std::uint32_t x = 0; x < base_w; ++x) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                std::memcpy(dst + x * 4, vram + a, 4);
                dst[x * 4 + 3] = 0x80u;
            }
        }
    } else if (psm == PSMCT16 || psm == PSMCT16S) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h * 2);
        for (std::uint32_t y = 0; y < base_h; ++y) {
            const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
            const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
            std::uint8_t *dst = unswiz.data() + static_cast<std::size_t>(y) * base_w * 2;
            for (std::uint32_t x = 0; x < base_w; ++x) {
                const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 2u);
                std::memcpy(dst + x * 2, vram + a, 2);
            }
        }
    } else {
        return 1ull;
    }
    const std::uint64_t key = content_key(unswiz.data(), unswiz.size());
    return key ? key : 1ull;
}

void copy_upload_to_vram_1x(const Image &im, const std::uint8_t *bytes, std::size_t n, std::uint32_t pixels, std::uint32_t lead_bits) {
    if (g_swizzle.empty() || !im.rrw || !pixels) return;
    if (g_state_vram_1x.size() < kMemorySize) g_state_vram_1x.assign(kMemorySize, 0);
    std::uint32_t f[5];
    fmt_words(im.dpsm, im.dbp, im.dbw, f);
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u;
    const std::uint32_t mask_x = (1u << pws) - 1u, mask_y = (1u << phs) - 1u;
    const std::uint32_t f0 = f[0], f1 = f[1], f2 = f[2];
    std::uint8_t *vram = g_state_vram_1x.data();
    const std::uint32_t *swz = g_swizzle.data();

    if (lead_bits == 0) {
        std::uint32_t k = 0;
        std::uint32_t x_off = im.done % im.rrw;
        std::uint32_t y = (im.dsay + im.done / im.rrw) & 0x7FFu;
        if (im.dpsm == PSMCT32 || im.dpsm == PSMZ32) {
            while (k < pixels) {
                const std::uint32_t span = std::min(pixels - k, im.rrw - x_off);
                const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
                const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
                const std::uint8_t *src = bytes + static_cast<std::size_t>(k) * 4;
                std::uint32_t i = 0;
                while (i < span && ((im.dsax + x_off + i) & 7u) != 0) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                    std::memcpy(vram + a, src + static_cast<std::size_t>(i) * 4, 4);
                    ++i;
                }
                for (; i + 8 <= span; i += 8) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                    const std::uint8_t *s = src + static_cast<std::size_t>(i) * 4;
                    std::memcpy(vram + a + 0, s + 0, 8);
                    std::memcpy(vram + a + 16, s + 8, 8);
                    std::memcpy(vram + a + 32, s + 16, 8);
                    std::memcpy(vram + a + 48, s + 24, 8);
                }
                for (; i < span; ++i) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                    std::memcpy(vram + a, src + static_cast<std::size_t>(i) * 4, 4);
                }
                k += span;
                x_off = 0;
                y = (y + 1) & 0x7FFu;
            }
            return;
        }
        if (im.dpsm == PSMCT16 || im.dpsm == PSMCT16S || im.dpsm == PSMZ16 || im.dpsm == PSMZ16S) {
            while (k < pixels) {
                const std::uint32_t span = std::min(pixels - k, im.rrw - x_off);
                const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
                const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
                const std::uint8_t *src = bytes + static_cast<std::size_t>(k) * 2;
                std::uint32_t i = 0;
                while (i < span && ((im.dsax + x_off + i) & 7u) != 0) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 2u);
                    std::memcpy(vram + a, src + static_cast<std::size_t>(i) * 2, 2);
                    ++i;
                }
                for (; i + 8 <= span; i += 8) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                    const std::uint8_t *s = src + static_cast<std::size_t>(i) * 2;
                    std::memcpy(vram + a + 0, s + 0, 2);
                    std::memcpy(vram + a + 4, s + 2, 2);
                    std::memcpy(vram + a + 16, s + 4, 2);
                    std::memcpy(vram + a + 20, s + 6, 2);
                    std::memcpy(vram + a + 32, s + 8, 2);
                    std::memcpy(vram + a + 36, s + 10, 2);
                    std::memcpy(vram + a + 48, s + 12, 2);
                    std::memcpy(vram + a + 52, s + 14, 2);
                }
                for (; i < span; ++i) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 2u);
                    std::memcpy(vram + a, src + static_cast<std::size_t>(i) * 2, 2);
                }
                k += span;
                x_off = 0;
                y = (y + 1) & 0x7FFu;
            }
            return;
        }
        if (im.dpsm == PSMT8) {
            while (k < pixels) {
                const std::uint32_t span = std::min(pixels - k, im.rrw - x_off);
                const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
                const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
                const std::uint8_t *src = bytes + k;
                std::uint32_t i = 0;
                while (i < span && ((im.dsax + x_off + i) & 3u) != 0) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                    vram[a] = src[i];
                    ++i;
                }
                for (; i + 4 <= span; i += 4) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                    vram[a + 0] = src[i + 0];
                    vram[a + 4] = src[i + 1];
                    vram[a + 16] = src[i + 2];
                    vram[a + 20] = src[i + 3];
                }
                for (; i < span; ++i) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 1u);
                    vram[a] = src[i];
                }
                k += span;
                x_off = 0;
                y = (y + 1) & 0x7FFu;
            }
            return;
        }
        if (im.dpsm == PSMT8H) {
            while (k < pixels) {
                const std::uint32_t span = std::min(pixels - k, im.rrw - x_off);
                const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
                const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
                const std::uint8_t *src = bytes + k;
                for (std::uint32_t i = 0; i < span; ++i) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                    vram[a + 3u] = src[i];
                }
                k += span;
                x_off = 0;
                y = (y + 1) & 0x7FFu;
            }
            return;
        }
        if (im.dpsm == PSMT4) {
            while (k < pixels) {
                const std::uint32_t span = std::min(pixels - k, im.rrw - x_off);
                const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
                const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
                for (std::uint32_t i = 0; i < span; ++i) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t sw = swz_row[x & mask_x];
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + (sw >> 1u)) & (kMemorySize - 1u);
                    const std::uint32_t ki = k + i;
                    const std::uint8_t src_b = bytes[ki >> 1u];
                    const std::uint8_t nib = (ki & 1u) ? (src_b >> 4u) : (src_b & 0xFu);
                    if (sw & 1u) vram[a] = static_cast<std::uint8_t>((vram[a] & 0x0Fu) | (nib << 4u));
                    else vram[a] = static_cast<std::uint8_t>((vram[a] & 0xF0u) | nib);
                }
                k += span;
                x_off = 0;
                y = (y + 1) & 0x7FFu;
            }
            return;
        }
        if (im.dpsm == PSMCT24 || im.dpsm == PSMZ24) {
            while (k < pixels) {
                const std::uint32_t span = std::min(pixels - k, im.rrw - x_off);
                const std::uint32_t *swz_row = swz + f2 + ((y & mask_y) << pws);
                const std::uint32_t row_base = f0 + (y >> phs) * f1 * 8192u;
                const std::uint8_t *src = bytes + static_cast<std::size_t>(k) * 3;
                for (std::uint32_t i = 0; i < span; ++i) {
                    const std::uint32_t x = (im.dsax + x_off + i) & 0x7FFu;
                    const std::uint32_t a = (row_base + (x >> pws) * 8192u + swz_row[x & mask_x]) & (kMemorySize - 4u);
                    std::memcpy(vram + a, src + static_cast<std::size_t>(i) * 3, 3);
                }
                k += span;
                x_off = 0;
                y = (y + 1) & 0x7FFu;
            }
            return;
        }
    }

    for (std::uint32_t k = 0; k < pixels; ++k) {
        const std::uint32_t p = im.done + k;
        const std::uint32_t x = (im.dsax + p % im.rrw) & 0x7FFu;
        const std::uint32_t y = (im.dsay + p / im.rrw) & 0x7FFu;
        const std::uint64_t bit = lead_bits + static_cast<std::uint64_t>(k) * im.bpp;
        const std::size_t byte_idx = static_cast<std::size_t>(bit >> 3);
        std::uint64_t raw64 = 0;
        if (byte_idx < n) std::memcpy(&raw64, bytes + byte_idx, std::min<std::size_t>(8, n - byte_idx));
        const std::uint32_t v = im.bpp == 32 ? static_cast<std::uint32_t>(raw64 >> (bit & 7u))
                                             : static_cast<std::uint32_t>((raw64 >> (bit & 7u)) & ((1ull << im.bpp) - 1ull));
        write_pixel_1x(f, x, y, v);
    }
}

std::uint64_t lookup_drawn_tex_key(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    std::uint64_t ident = 0;
    if (g_dec_on && tw <= 10 && th <= 10) {
        if (!texture_id(w, ident)) return 1ull;
        auto it = g_ident_tex_key.find(ident);
        if (it != g_ident_tex_key.end()) return it->second;
    }
    const std::uint32_t dbp = w[12] & 0x3FFFu;
    std::uint64_t key = g_dbp_tex_key[dbp];
    if (key && key != 1ull) {
        auto it = g_tex_index.find(key);
        if (it == g_tex_index.end() || it->second.orig_w != base_w || it->second.orig_h != base_h) key = 1ull;
    }
    if ((!key || key == 1ull) && !g_state_vram_1x.empty()) {
        key = recover_state_vram_tex_key(w, base_w, base_h);
        if (!ident) note_tex_upload_key(dbp, key);
        else track_tex_key(key);
    }
    if (ident != 0) {
        if (g_ident_tex_key.size() >= 16384) g_ident_tex_key.clear();
        g_ident_tex_key[ident] = key ? key : 1ull;
    }
    return key;
}

std::uint64_t clut_tex_key(const std::uint32_t *w, std::uint64_t base_key) {
    if (!base_key || base_key == 1ull) return base_key;
    const std::uint32_t tpsm = w[14];
    const bool eight = (tpsm == PSMT8 || tpsm == PSMT8H);
    const bool four = (tpsm == PSMT4 || tpsm == PSMT4HL || tpsm == PSMT4HH);
    if (!eight && !four) return base_key;
    if (g_dump_clut.size() < kClutSlots) return base_key;
    const std::uint32_t cpsm = w[16], csa = w[17], clut_slot = w[22] % kClutSlots;
    const std::uint32_t count = eight ? 256u : 16u;
    const std::uint32_t start = eight ? 0u : (csa & 15u) * 16u;
    const std::uint32_t mask = (cpsm == PSMCT32) ? 0xFFFFFFFFu : (cpsm == PSMCT24) ? 0x00FFFFFFu : 0x0000FFFFu;
    std::uint64_t h = 0xcbf29ce484222325ull;
    const auto &slot = g_dump_clut[clut_slot];
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t e = slot[(start + k) & 511u] & mask;
        h ^= e;
        h *= 0x100000001b3ull;
    }
    const std::uint64_t combined = mix64(base_key, h);
    return (combined && combined != 1ull) ? combined : base_key;
}

void dump_drawn_texture(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    if (!g_tex_dump_enabled || g_state_vram_1x.size() < kMemorySize || g_swizzle.empty() || base_w > 1024 || base_h > 1024) return;
    if (rendered(pages(w[12], w[13], w[14], 0, 0, static_cast<int>(base_w) - 1, static_cast<int>(base_h) - 1))) return;
    const std::uint64_t base_key = lookup_drawn_tex_key(w, base_w, base_h);
    const std::uint64_t key = clut_tex_key(w, base_key);
    if (!key || key == 1ull) return;
    if (!g_dumped_tex_keys.insert(key).second) return;

    if (g_dump_clut.size() < kClutSlots) g_dump_clut.assign(kClutSlots, {});
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(base_w) * base_h * 4);
    const std::uint32_t *tf = w + 25;
    for (std::uint32_t y = 0; y < base_h; ++y) {
        for (std::uint32_t x = 0; x < base_w; ++x) {
            const std::uint32_t raw = read_pixel_1x(tf, x, y);
            const std::uint32_t c = convert_texel_1x(w, raw);
            const std::size_t idx = (static_cast<std::size_t>(y) * base_w + x) * 4;
            rgba[idx + 0] = static_cast<std::uint8_t>(c & 0xFFu);
            rgba[idx + 1] = static_cast<std::uint8_t>((c >> 8u) & 0xFFu);
            rgba[idx + 2] = static_cast<std::uint8_t>((c >> 16u) & 0xFFu);
            const std::uint32_t ps2_a = c >> 24u;
            rgba[idx + 3] = (ps2_a >= 128u) ? 255u : static_cast<std::uint8_t>(ps2_a << 1u);
        }
    }

    char fname[32] = {};
    std::snprintf(fname, sizeof fname, "%016llx.png", static_cast<unsigned long long>(key));
    const std::filesystem::path dump_dir = os::path(g_tex_dump_dir);
    const std::filesystem::path png_path = dump_dir / fname;
    const std::string png_utf8 = os::utf8(png_path);
    if (!write_png_rgba(png_utf8, base_w, base_h, rgba.data())) return;

#if defined(_WIN32)
    struct _stat64 st = {};
    if (::_wstat64(png_path.c_str(), &st) != 0) return;
    const std::uint64_t mtime_ns = static_cast<std::uint64_t>(st.st_mtime) * 1000000000ULL;
#elif defined(__linux__)
    struct stat st = {};
    if (::stat(png_utf8.c_str(), &st) != 0) return;
    const std::uint64_t mtime_ns = static_cast<std::uint64_t>(st.st_mtim.tv_sec) * 1000000000ULL + static_cast<std::uint64_t>(st.st_mtim.tv_nsec);
#else
    struct stat st = {};
    if (::stat(png_utf8.c_str(), &st) != 0) return;
    const std::uint64_t mtime_ns = static_cast<std::uint64_t>(st.st_mtime) * 1000000000ULL;
#endif
    const auto fsize = static_cast<std::uint64_t>(st.st_size);

    std::error_code ec;
    const std::filesystem::path tsv_path = dump_dir / "textures_index.tsv";
    const bool need_header = !std::filesystem::exists(tsv_path, ec);
    if (std::FILE *f = os::open(os::utf8(tsv_path).c_str(), "ab")) {
        if (need_header) std::fprintf(f, "# key_hex\twidth\theight\tmtime_ns\tsize_bytes\trel_path\n");
        std::fprintf(f, "%016llx\t%u\t%u\t%llu\t%llu\t%s\n", static_cast<unsigned long long>(key), base_w, base_h,
                     static_cast<unsigned long long>(mtime_ns), static_cast<unsigned long long>(fsize), fname);
        std::fclose(f);
    }

    if (g_tex_overrides_enabled && g_tex_index.find(key) == g_tex_index.end()) {
        TexIndexEntry &e = g_tex_index[key];
        e.orig_w = base_w;
        e.orig_h = base_h;
        e.files.push_back({png_utf8, mtime_ns, fsize});
        e.active_path = png_utf8;
        e.tracked = true;
        g_tracked_tex_keys.push_back(key);
        note_tex_size_in_index(base_w, base_h);
    }
}

// Called during plan_decodes: never calls stat(); reads only in-memory flags updated at upload time and every 120 frames at frame end.

// The decoding thread of the replacement pictures (DecodedPng)
struct PcsxFit;
struct PngJob {
    std::string path;
    std::shared_ptr<DecodedPng> png;
    std::shared_ptr<PcsxFit> fit;  // a PCSX2 pack picture: how it goes onto the game's texture (null for this runtime's own packs)
};
// How a picture of a PCSX2 pack becomes the texture the draws read: the game's texture is base_w x base_h; the picture covers the rectangle
// x0,y0 - x1,y1 of it (all of it, or the CLAMP region PCSX2 named it by). The result is the whole texture 2, 4 or 8 times bigger (the
// scale nearest to the picture's, at most 64 MB): the picture resized into its rectangle, the rest the game's texels (orig, when a region).
struct PcsxFit {
    std::uint32_t base_w = 0, base_h = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<std::uint32_t> orig;
    const ButtonOverlay *overlay = nullptr;  // button icons laid over the result (no file: the game's texels, orig, are the picture)
};
std::mutex g_png_lock;
std::condition_variable g_png_wake;
std::deque<PngJob> g_png_jobs;
bool g_png_thread_started = false;
std::uint64_t g_kept_png_bytes = 0;
constexpr std::uint64_t kKeptPngBytes = 1536ull << 20;
std::vector<HoldsPng *> g_kept_pngs;
std::atomic<unsigned> g_png_done{0};
std::atomic<std::uint64_t> g_png_us{0};

// one texel of a picture read between its texels (bilinear), for resizing
std::uint32_t sample_bilinear(const std::vector<std::uint32_t> &src, std::uint32_t w, std::uint32_t h, float u, float v) {
    u = std::clamp(u - 0.5f, 0.0f, static_cast<float>(w - 1));
    v = std::clamp(v - 0.5f, 0.0f, static_cast<float>(h - 1));
    const std::uint32_t x0 = static_cast<std::uint32_t>(u), y0 = static_cast<std::uint32_t>(v);
    const std::uint32_t x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    const float fx = u - x0, fy = v - y0;
    const std::uint32_t c00 = src[y0 * w + x0], c10 = src[y0 * w + x1], c01 = src[y1 * w + x0], c11 = src[y1 * w + x1];
    std::uint32_t out = 0;
    for (int ch = 0; ch < 32; ch += 8) {
        const float a = ((c00 >> ch) & 255u) * (1 - fx) + ((c10 >> ch) & 255u) * fx, b = ((c01 >> ch) & 255u) * (1 - fx) + ((c11 >> ch) & 255u) * fx;
        out |= static_cast<std::uint32_t>(std::lround(a * (1 - fy) + b * fy)) << ch;
    }
    return out;
}

// a picture of w x h made dw x dh: averaged over its texels when it gets smaller, bilinear when it gets bigger
void resize_picture(const std::vector<std::uint32_t> &src, std::uint32_t w, std::uint32_t h, std::uint32_t dw, std::uint32_t dh,
                    std::uint32_t *dst, std::uint32_t dst_pitch) {
    const float sx = static_cast<float>(w) / dw, sy = static_cast<float>(h) / dh;
    for (std::uint32_t y = 0; y < dh; ++y)
        for (std::uint32_t x = 0; x < dw; ++x) {
            if (sx <= 1.0f && sy <= 1.0f) {
                dst[y * dst_pitch + x] = sample_bilinear(src, w, h, (x + 0.5f) * sx, (y + 0.5f) * sy);
                continue;
            }
            const std::uint32_t ax = static_cast<std::uint32_t>(x * sx), bx = std::max(ax + 1, std::min(w, static_cast<std::uint32_t>(std::ceil((x + 1) * sx))));
            const std::uint32_t ay = static_cast<std::uint32_t>(y * sy), by = std::max(ay + 1, std::min(h, static_cast<std::uint32_t>(std::ceil((y + 1) * sy))));
            std::uint32_t sum[4] = {}, n = 0;
            for (std::uint32_t yy = ay; yy < by && yy < h; ++yy)
                for (std::uint32_t xx = ax; xx < bx && xx < w; ++xx, ++n) {
                    const std::uint32_t c = src[yy * w + xx];
                    for (int ch = 0; ch < 4; ++ch) sum[ch] += (c >> (ch * 8)) & 255u;
                }
            std::uint32_t out = 0;
            for (int ch = 0; ch < 4; ++ch) out |= ((sum[ch] + n / 2) / std::max(n, 1u)) << (ch * 8);
            dst[y * dst_pitch + x] = out;
        }
}

bool fit_pcsx_picture(DecodedPng &png, const PcsxFit &fit) {
    const std::uint32_t rw = fit.x1 - fit.x0, rh = fit.y1 - fit.y0;
    if (!rw || !rh || !png.w || !png.h) return false;
    // the scale: the power of two nearest to the picture's, no more than 8, and the result at most 16 Mi texels
    const float scale = std::max(static_cast<float>(png.w) / rw, static_cast<float>(png.h) / rh);
    std::uint32_t k = scale >= 5.66f ? 3u : scale >= 2.83f ? 2u : scale >= 1.41f ? 1u : 0u;
    while (k > 0 && (static_cast<std::uint64_t>(fit.base_w) << k) * (static_cast<std::uint64_t>(fit.base_h) << k) > (16ull << 20)) --k;
    const std::uint32_t ow = fit.base_w << k, oh = fit.base_h << k;
    const bool whole = fit.x0 == 0 && fit.y0 == 0 && rw == fit.base_w && rh == fit.base_h;
    if (whole && png.w == ow && png.h == oh) return true;
    std::vector<std::uint32_t> out(static_cast<std::size_t>(ow) * oh);
    if (!whole) {
        if (fit.orig.size() < static_cast<std::size_t>(fit.base_w) * fit.base_h) return false;
        for (std::uint32_t y = 0; y < oh; ++y)
            for (std::uint32_t x = 0; x < ow; ++x) out[static_cast<std::size_t>(y) * ow + x] = fit.orig[(y >> k) * fit.base_w + (x >> k)];
    }
    resize_picture(png.words, png.w, png.h, rw << k, rh << k, out.data() + (static_cast<std::size_t>(fit.y0) << k) * ow + (fit.x0 << k), ow);
    png.words = std::move(out);
    png.w = ow, png.h = oh;
    return true;
}

bool ends_with_ci(const std::string &s, const char *suffix) {
    const std::size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i)
        if (std::tolower(static_cast<unsigned char>(s[s.size() - n + i])) != suffix[i]) return false;
    return true;
}

// the icons over a picture of the texture (alpha 0 keeps the texel, above 0 replaces it; PS2 alpha, 128 opaque)
void lay_button_icons(DecodedPng &png, const ButtonOverlay &ov, std::uint32_t base_w) {
    const bool hd = png.w > base_w;
    const std::vector<std::uint32_t> *src = hd ? &ov.hd : &ov.lo;
    std::uint32_t sw = hd ? ov.hd_w : ov.lo_w, sh = hd ? ov.hd_h : ov.lo_h;
    if (src->empty()) src = hd ? &ov.lo : &ov.hd, sw = hd ? ov.lo_w : ov.hd_w, sh = hd ? ov.lo_h : ov.hd_h;
    if (src->empty() || !sw || !sh || !png.w || !png.h) return;
    const bool by_ref = !ov.ref.empty();
    if (by_ref && (png.w != ov.ref_w || png.h != ov.ref_h)) return;
    std::vector<std::uint32_t> sized;
    if (sw != png.w || sh != png.h) {
        sized.resize(static_cast<std::size_t>(png.w) * png.h);
        resize_picture(*src, sw, sh, png.w, png.h, sized.data(), png.w);
        src = &sized;
    }
    for (std::size_t i = 0; i < png.words.size() && i < src->size(); ++i) {
        const std::uint32_t c = (*src)[i], a = c >> 24;
        if (!a) continue;
        if (by_ref && (!(ov.ref[i] >> 24) || !near_ref(png.words[i], ov.ref[i]))) continue;  // a line or a text of this page
        png.words[i] = (c & 0xFFFFFFu) | (((a * 128u + 127u) / 255u) << 24);
    }
}

void decode_one(PngJob &job) {
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint32_t> words;
    const auto t0 = std::chrono::steady_clock::now();
    bool ok = false;
    const bool own = job.fit && job.path.empty();
    if (own) {  // button icons over the game's own texels (all of the texture: nothing to fit)
        w = job.fit->base_w, h = job.fit->base_h, words = job.fit->orig;
        ok = !words.empty() && words.size() == static_cast<std::size_t>(w) * h;
    } else {
        ok = job.fit ? (ends_with_ci(job.path, ".dds") ? decode_dds_rgba(job.path, w, h, words) : decode_png_rgba_ps2(job.path, w, h, words, true))
                     : decode_png_rgba_ps2(job.path, w, h, words);
    }
    job.png->w = w;
    job.png->h = h;
    job.png->words = std::move(words);
    if (ok && job.fit && !own) ok = fit_pcsx_picture(*job.png, *job.fit);
    if (ok && job.fit && job.fit->overlay) lay_button_icons(*job.png, *job.fit->overlay, job.fit->base_w);
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) std::fprintf(stderr, "[gpu] could not read the HD texture %s\n", job.path.c_str());
    const unsigned n = ++g_png_done;
    const std::uint64_t total = g_png_us += static_cast<std::uint64_t>(us);
    if (std::getenv("PS2_TEX_LOG") && (n % 20 == 0 || n < 3))
        std::fprintf(stderr, "[gpu] %u HD textures decoded, %.1f ms each\n", n, total / 1000.0 / n);
    job.png->state.store(ok ? 1 : 2, std::memory_order_release);
}

void queue_png(PngJob job) {
#ifdef __EMSCRIPTEN__
    decode_one(job);
#else
    static const bool now = os::env("PS2_TEX_DECODE_NOW") == "1";  // (tests: decoded on the spot, so every run shows the same pictures)
    if (now) {
        decode_one(job);
        return;
    }
    {
        std::lock_guard<std::mutex> hold(g_png_lock);
        g_png_jobs.push_back(std::move(job));
        if (!g_png_thread_started) {
            g_png_thread_started = true;
            const unsigned cores = std::thread::hardware_concurrency();
            const int threads = static_cast<int>(std::max(2u, std::min(6u, cores / 2)));
            for (int i = 0; i < threads; ++i)
                std::thread([] {
                    for (;;) {
                        PngJob job;
                        {
                            std::unique_lock<std::mutex> hold(g_png_lock);
                            g_png_wake.wait(hold, [] { return !g_png_jobs.empty(); });
                            job = std::move(g_png_jobs.front());
                            g_png_jobs.pop_front();
                        }
                        decode_one(job);
                    }
                }).detach();
        }
    }
    g_png_wake.notify_one();
#endif
}

void ask_png(TexIndexEntry &e) {
    e.png = std::make_shared<DecodedPng>();
    e.png->path = e.active_path;
    e.png->size = e.disk_size;
    e.png->mtime_sec = e.disk_mtime_sec;
    queue_png({e.active_path, e.png, nullptr});
}

// (diagnostic) the HD space filling up: every HD texture is uploaded again when next used
void note_override_flush(std::uint32_t words) {
    static unsigned flushes = 0;
    if (os::env("PS2_TEX_LOG") == "2" && ++flushes <= 200)
        std::fprintf(stderr, "[gpu] HD space full (%u of %u MB used, next %u KB): starting over (#%u)\n", g_override_used >> 18, g_override_words >> 18, words >> 8, flushes);
}

void forget_png(HoldsPng &e) {
    if (e.png && e.png->state.load(std::memory_order_acquire) == 1) {
        const std::uint64_t bytes = e.png->words.size() * 4ull;
        g_kept_png_bytes = g_kept_png_bytes > bytes ? g_kept_png_bytes - bytes : 0;
    }
    auto it = std::find(g_kept_pngs.begin(), g_kept_pngs.end(), &e);
    if (it != g_kept_pngs.end()) g_kept_pngs.erase(it);
    e.png.reset();
}

// a decoded picture stays in memory (to go back into the override space without decoding it again) while all of them fit in kKeptPngBytes;
// past that, the ones kept longest are let go until this one fits (decoded again when needed; until 23/12 all of them at once, which
// sent every HD texture back to the decoding threads once the HD space came round)
void keep_png(HoldsPng &e) {
    if (std::find(g_kept_pngs.begin(), g_kept_pngs.end(), &e) != g_kept_pngs.end()) return;
    const std::uint64_t bytes = e.png->words.size() * 4ull;
    std::size_t drop = 0;
    while (drop < g_kept_pngs.size() && g_kept_png_bytes + bytes > kKeptPngBytes) {
        HoldsPng *k = g_kept_pngs[drop++];
        const std::uint64_t kb = k->png ? k->png->words.size() * 4ull : 0;
        g_kept_png_bytes = g_kept_png_bytes > kb ? g_kept_png_bytes - kb : 0;
        k->png.reset();
    }
    if (drop) {
        static unsigned lets = 0;
        if (os::env("PS2_TEX_LOG") == "2" && ++lets <= 200)
            std::fprintf(stderr, "[gpu] kept HD pictures past %llu MB: the %zu kept longest let go (#%u)\n", static_cast<unsigned long long>(kKeptPngBytes >> 20), drop, lets);
        g_kept_pngs.erase(g_kept_pngs.begin(), g_kept_pngs.begin() + static_cast<std::ptrdiff_t>(drop));
    }
    g_kept_pngs.push_back(&e);
    g_kept_png_bytes += bytes;
}

// ---- HD texture packs made for PCSX2 (the files of its textures\<serial>\replacements folder) ----
// PCSX2 names each replacement by its texture cache key (pcsx2/GS/Renderers/HW/GSTextureReplacements.cpp; GSTextureCache.cpp
// HashCacheKey::Create, HashTextureLevel, SourceRegion::Create; GSClut.cpp Read32): XXH3-64 of the texture as the GS memory holds it,
// XXH3-64 of its palette as RGBA32 (TEXA applied), the size of the CLAMP region read, and PSM | TW << 6 | TH << 10 (with TEXA's
// TA0 << 15, AEM << 23, TA1 << 24 for 24 and 16-bit colour). The same is worked out here for each textured draw and looked up.

bool pcsx_palette(std::uint32_t psm) { return psm == PSMT8 || psm == PSMT8H || psm == PSMT4 || psm == PSMT4HL || psm == PSMT4HH; }
bool pcsx_texa(std::uint32_t psm) { return psm == PSMCT24 || psm == PSMCT16 || psm == PSMCT16S || psm == 0x31u || psm == 0x32u || psm == 0x3Au; }

// SourceRegion: bits 0-15 min x, 16-31 max x (end), 32-47 min y, 48-63 max y; 0 when the whole width / height is read
std::uint64_t pcsx_region(const std::uint32_t *w) {
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    const std::uint32_t wms = (w[7] >> 24) & 3u, wmt = (w[7] >> 26) & 3u;
    const std::uint32_t minu = w[18] & 0x3FFu, maxu = w[18] >> 16, minv = w[19] & 0x3FFu, maxv = w[19] >> 16;
    std::uint64_t r = 0;
    const auto set = [](std::uint32_t lo, std::uint32_t hi) { return static_cast<std::uint64_t>(lo & 0xFFFFu) | (static_cast<std::uint64_t>(hi & 0xFFFFu) << 16); };
    if (wms == 2 && maxu >= minu) {
        const std::uint32_t rw = maxu - minu + 1;
        if (rw < (1u << tw) || maxu >= (1u << tw)) r |= set(minu, maxu + 1);
    } else if (wms == 3 && minu != 0) {
        const std::uint32_t rw = ((minu | maxu) - maxu) + 1;
        if (rw < (1u << tw) || (maxu != 0 && rw <= (1u << tw))) r |= set(maxu, (minu | maxu) + 1);
    }
    if (wmt == 2 && maxv >= minv) {
        const std::uint32_t rh = maxv - minv + 1;
        if (rh < (1u << th) || maxv >= (1u << th)) r |= set(minv, maxv + 1) << 32;
    } else if (wmt == 3 && minv != 0) {
        const std::uint32_t rh = ((minv | maxv) - maxv) + 1;
        if (rh < (1u << th) || (maxv != 0 && rh <= (1u << th))) r |= set(maxv, (minv | maxv) + 1) << 32;
    }
    return r;
}

// The region as PCSX2 1.7 made it in 2023 (packs dumped then, such as the FFX pack, name a horizontal region as wide as the texture,
// but never a vertical one as tall as it): any horizontal region clamp counts, the vertical one as now.
std::uint64_t pcsx_region_legacy(const std::uint32_t *w) {
    const std::uint32_t wms = (w[7] >> 24) & 3u;
    const std::uint32_t minu = w[18] & 0x3FFu, maxu = w[18] >> 16;
    std::uint64_t r = pcsx_region(w) & 0xFFFFFFFF00000000ull;
    const auto set = [](std::uint32_t lo, std::uint32_t hi) { return static_cast<std::uint64_t>(lo & 0xFFFFu) | (static_cast<std::uint64_t>(hi & 0xFFFFu) << 16); };
    if (wms == 2 && maxu >= minu) r |= set(minu, maxu + 1);
    else if (wms == 3 && minu != 0) r |= set(maxu, (minu | maxu) + 1);
    return r;
}

// HashTextureLevel (PCSX2): the texture's blocks as stored, or, for textures smaller than a block, formats that do not fill the 32 bits,
// and regions, the texels expanded (palette indices as bytes, other formats as RGBA32 with TEXA) row by row.
std::uint64_t pcsx_texture_hash(const std::uint32_t *w, std::uint64_t region) {
    const std::uint32_t psm = w[14], TW = w[15] & 0xFFu, TH = w[15] >> 8;
    const std::uint32_t *f = w + 25;
    int bsx = 8, bsy = 8;
    std::uint32_t fmsk = 0xFFFFFFFFu;
    switch (psm) {
    case PSMCT16: case PSMCT16S: case 0x32u: case 0x3Au: bsx = 16, bsy = 8, fmsk = 0x80F8F8F8u; break;
    case PSMT8: bsx = 16, bsy = 16; break;
    case PSMT4: bsx = 32, bsy = 16; break;
    case PSMCT24: case 0x31u: fmsk = 0x00FFFFFFu; break;
    case PSMT8H: fmsk = 0xFF000000u; break;
    case PSMT4HL: fmsk = 0x0F000000u; break;
    case PSMT4HH: fmsk = 0xF0000000u; break;
    default: break;
    }
    const bool has_x = static_cast<std::uint32_t>(region) != 0, has_y = (region >> 32) != 0;
    const int min_x = static_cast<std::int16_t>(region & 0xFFFFu), max_x = static_cast<std::int16_t>((region >> 16) & 0xFFFFu);
    const int min_y = static_cast<std::int16_t>((region >> 32) & 0xFFFFu), max_y = static_cast<std::int16_t>(region >> 48);
    const int tw = has_x ? max_x - min_x : 1 << TW, th = has_y ? max_y - min_y : 1 << TH;
    const int left = has_x ? min_x : 0, top = has_y ? min_y : 0, right = has_x ? max_x : tw, bottom = has_y ? max_y : th;
    const int bl = left / bsx * bsx, bt = top / bsy * bsy, br = (right + bsx - 1) / bsx * bsx, bb = (bottom + bsy - 1) / bsy * bsy;
    std::vector<std::uint8_t> data;
    std::uint32_t shift = 0, mask = 0;
    if (tw < bsx || th < bsy || fmsk != 0xFFFFFFFFu || max_x > 0 || min_y > 0) {
        const bool pal = pcsx_palette(psm);
        const std::size_t bpp = pal ? 1 : 4, row_size = static_cast<std::size_t>(tw) * bpp, skip = static_cast<std::size_t>(left - bl);  // (PCSX2 skips left - bl bytes, also for 4-byte texels)
        std::vector<std::uint8_t> row(static_cast<std::size_t>(br - bl) * bpp);
        data.reserve(row_size * th);
        for (int y = top; y < top + th; ++y) {
            for (int x = bl; x < br; ++x) {
                const std::uint32_t raw = read_pixel_1x(f, static_cast<std::uint32_t>(x) & 0x7FFu, static_cast<std::uint32_t>(y) & 0x7FFu);
                if (pal) row[x - bl] = static_cast<std::uint8_t>(raw);
                else {
                    const std::uint32_t c = convert_texel_1x(w, raw);
                    std::memcpy(&row[static_cast<std::size_t>(x - bl) * 4], &c, 4);
                }
            }
            const std::size_t n = std::min(row_size, row.size() > skip ? row.size() - skip : 0);
            data.insert(data.end(), row.begin() + skip, row.begin() + skip + n);
            data.resize(data.size() + (row_size - n), 0);
        }
    } else {
        data.reserve(static_cast<std::size_t>((br - bl) / bsx) * ((bb - bt) / bsy) * 256);
        for (int by = bt; by < bb; by += bsy)
            for (int bx = bl; bx < br; bx += bsx) {
                const std::uint32_t word = loc_at_1x(f, static_cast<std::uint32_t>(bx) & 0x7FFu, static_cast<std::uint32_t>(by) & 0x7FFu, shift, mask);
                const std::size_t at = (static_cast<std::size_t>(word) * 4) & ~static_cast<std::size_t>(255) & (kMemorySize - 1);
                data.insert(data.end(), g_state_vram_1x.begin() + at, g_state_vram_1x.begin() + at + 256);
            }
    }
    return XXH3_64bits(data.data(), data.size());
}

// the palette as GSClut::Read32 leaves it: 16 or 256 RGBA32 entries (16-bit entries expanded with TEXA)
std::uint64_t pcsx_clut_hash(const std::uint32_t *w) {
    const std::uint32_t psm = w[14], cpsm = w[16], csa = w[17];
    const bool eight = psm == PSMT8 || psm == PSMT8H;
    const auto &slot = g_dump_clut[w[22] % kClutSlots];
    std::uint32_t e[256];
    const std::uint32_t n = eight ? 256u : 16u;
    const bool wide = cpsm == PSMCT32 || cpsm == PSMCT24;
    for (std::uint32_t k = 0; k < n; ++k) {
        std::uint32_t at;
        if (eight) at = wide ? std::min(k / 16 * 16 + (csa & 15u) * 16u, 240u) + (k & 15u) : k;
        else at = ((csa & 15u) * 16u + k) & 511u;
        e[k] = wide ? slot[at] : expand16_1x(slot[at] & 0xFFFFu, w);
    }
    return XXH3_64bits(e, n * 4);
}

std::uint32_t pcsx_bits(const std::uint32_t *w) {
    const std::uint32_t psm = w[14];
    std::uint32_t bits = psm | ((w[15] & 0xFu) << 6) | (((w[15] >> 8) & 0xFu) << 10);
    if (pcsx_texa(psm)) bits |= ((w[20] & 0xFFu) << 15) | ((w[0] & 32768u) ? 1u << 23 : 0u) | (((w[20] >> 8) & 0xFFu) << 24);
    return bits;
}

// the pack's file names, as GSTextureReplacements::ParseReplacementName reads them (also the older names with the whole region)
bool parse_pcsx_name(const std::string &file, PcsxName &n) {
    const char *s = file.c_str();
    unsigned long long a = 0, b = 0, r = 0;
    unsigned rw = 0, rh = 0, bits = 0;
    char dot = 0;
    const auto done = [&](unsigned long long tex, unsigned long long clut, unsigned w_, unsigned h_) {
        n.tex = tex, n.clut = clut, n.rw = w_, n.rh = h_, n.bits = bits & ~(1u << 14);  // bit 14 was TCC in older names
        return true;
    };
    const auto region_size = [&](unsigned long long bits64, unsigned &w_, unsigned &h_) {
        w_ = static_cast<unsigned>(static_cast<std::int16_t>((bits64 >> 16) & 0xFFFFu) - static_cast<std::int16_t>(bits64 & 0xFFFFu)) & 0xFFFFu;
        h_ = static_cast<unsigned>(static_cast<std::int16_t>(bits64 >> 48) - static_cast<std::int16_t>((bits64 >> 32) & 0xFFFFu)) & 0xFFFFu;
    };
    if (std::sscanf(s, "%llx-%llx-r%ux%u-%8x%c", &a, &b, &rw, &rh, &bits, &dot) == 6 && dot == '.') return done(a, b, rw, rh);
    if (std::sscanf(s, "%llx-r%ux%u-%8x%c", &a, &rw, &rh, &bits, &dot) == 5 && dot == '.') return done(a, 0, rw, rh);
    if (std::sscanf(s, "%llx-%llx-r%llx-%8x%c", &a, &b, &r, &bits, &dot) == 5 && dot == '.') { region_size(r, rw, rh); return done(a, b, rw, rh); }
    if (std::sscanf(s, "%llx-r%llx-%8x%c", &a, &r, &bits, &dot) == 4 && dot == '.') { region_size(r, rw, rh); return done(a, 0, rw, rh); }
    if (std::sscanf(s, "%llx-%llx-%8x%c", &a, &b, &bits, &dot) == 4 && dot == '.') return done(a, b, 0, 0);
    if (std::sscanf(s, "%llx-%8x%c", &a, &bits, &dot) == 3 && dot == '.') return done(a, 0, 0, 0);
    return false;
}

bool read_disc_ref_recipe(const std::string &path, DiscRef &d) {
    std::ifstream f(os::path(path));
    std::string line;
    while (f && std::getline(f, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        char word[16] = {};
        int used = 0;
        if (std::sscanf(line.c_str(), "%15s%n", word, &used) != 1) continue;
        const char *rest = line.c_str() + used;
        if (std::strcmp(word, "size") == 0) std::sscanf(rest, "%u %u", &d.w, &d.h);
        else if (std::strcmp(word, "area") == 0) std::sscanf(rest, "%u %u %u %u", &d.x0, &d.y0, &d.x1, &d.y1);
        else if (std::strcmp(word, "indices") == 0) {
            unsigned long long h = 0;
            if (std::sscanf(rest, "%u %u %u %u %llx", &d.x0, &d.y0, &d.x1, &d.y1, &h) == 5) d.by_indices = true, d.index_hash = h;
        }
        else if (std::strcmp(word, "lz") == 0) {
            std::vector<LzPage> *into = &d.lz;
            char token[32] = {};
            bool first = true;
            for (int skip = 0; std::sscanf(rest, "%31s%n", token, &skip) == 1; rest += skip, first = false) {
                if (first && !std::isdigit(static_cast<unsigned char>(token[0]))) {
                    d.lz_by_program.emplace_back(token, std::vector<LzPage>{});
                    into = &d.lz_by_program.back().second;
                    continue;
                }
                char *end = nullptr;
                LzPage page;
                page.sector = static_cast<std::uint32_t>(std::strtoul(token, &end, 10));
                if (end == token) break;
                if (*end == '@') {
                    page.dx = static_cast<int>(std::strtol(end + 1, &end, 10));
                    if (*end == ',') page.dy = static_cast<int>(std::strtol(end + 1, &end, 10));
                }
                into->push_back(page);
            }
        } else if (std::strcmp(word, "raw") == 0) {
            unsigned long long a = 0, b = 0;
            if (std::sscanf(rest, "%llu %llu", &a, &b) == 2) d.raw.emplace_back(a, b);
        }
    }
    return d.w && d.h && d.w <= 1024 && d.h <= 1024 && d.x1 > d.x0 && d.y1 > d.y0 && d.x1 <= d.w && d.y1 <= d.h &&
           (d.by_indices || !d.lz.empty() || !d.raw.empty());
}

// FFX's LZ (kinds 1 and 2), as the game unpacks its files
bool unpack_ffx_lz(const std::uint8_t *p, std::size_t avail, std::vector<std::uint8_t> &out) {
    if (avail < 5 || (p[0] != 1 && p[0] != 2)) return false;
    const int kind = p[0];
    std::uint32_t size;
    std::memcpy(&size, p + 1, 4);
    out.clear();
    std::size_t i = 5;
    auto next = [&](int &v) { if (i >= avail) return false; v = p[i++]; return true; };
    for (;;) {
        int c;
        if (!next(c)) return false;
        if (c & 0x80) {
            int lo;
            if (!next(lo)) return false;
            const int len = kind == 2 ? ((c >> 4) & 7) + 3 : ((c >> 3) & 15) + 3;
            const std::size_t back = static_cast<std::size_t>(kind == 2 ? (((c & 15) << 8) | lo) : (((c & 7) << 8) | lo)) + 1;
            for (int k = 0; k < len; ++k) out.push_back(out.size() >= back ? out[out.size() - back] : 0);
        } else if (c == 0) break;
        else if (c < 0x7E) {
            for (int k = 0; k < c; ++k) { int b; if (!next(b)) return false; out.push_back(static_cast<std::uint8_t>(b)); }
        } else if (c == 0x7E) {
            int n, b;
            if (!next(n) || !next(b)) return false;
            out.insert(out.end(), static_cast<std::size_t>(n) + 4, static_cast<std::uint8_t>(b));
        } else {
            int lo, hi, b;
            if (!next(lo) || !next(hi) || !next(b)) return false;
            out.insert(out.end(), static_cast<std::size_t>((hi << 8) | lo), static_cast<std::uint8_t>(b));
        }
        if (out.size() > size) return false;
    }
    return out.size() == size;
}

// a piece of the disc image with a file handle of its own (the game's disc reads run on other threads, through ps2::disc's)
bool read_disc_bytes(std::uint64_t at, std::size_t size, std::vector<std::uint8_t> &out) {
    const std::string &path = g_options.disc_path;
    if (path.empty() || path[0] == '@') return false;  // a packed web bundle has no image file
    std::ifstream f(os::path(path), std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::uint64_t total = static_cast<std::uint64_t>(f.tellg());
    if (at >= total) return false;
    size = static_cast<std::size_t>(std::min<std::uint64_t>(size, total - at));
    out.resize(size);
    f.seekg(static_cast<std::streamoff>(at));
    return static_cast<bool>(f.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(size)));
}

// the .ref picture of a DiscRef (see DiscRef), as decode_png_rgba_ps2 gives a .ref.png: red, green, blue and the PNG's own alpha (255 in the area)
bool make_disc_ref(ButtonOverlay &ov, std::string &why) {
    DiscRef &d = ov.disc;
    d.tried = true;
    const std::size_t n = static_cast<std::size_t>(d.w) * d.h;
    std::vector<std::vector<std::uint32_t>> pages;  // each page's texels as the game shows them: colour and alpha 0..128
    const auto add_page = [&](const std::uint8_t *palette, const std::uint8_t *indices) {
        std::vector<std::uint32_t> page(n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t k = indices[i], csm1 = (k & ~0x18u) | ((k & 0x08u) << 1) | ((k & 0x10u) >> 1);
            std::memcpy(&page[i], palette + csm1 * 4, 4);
        }
        pages.push_back(std::move(page));
    };
    // the pages of the disc's own version: the program it boots (FFX: SCES_504.92 for the German disc), else the line without a name
    const std::vector<LzPage> *sectors = &d.lz;
    std::string program = os::utf8(os::path(g_options.program_path).filename());
    for (char &c : program) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (const auto &[name, list] : d.lz_by_program) {
        std::string upper = name;
        for (char &c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (upper == program) sectors = &list;
    }
    std::vector<std::pair<int, int>> where;  // each page's picture, from where the area has it
    for (const LzPage &lz : *sectors) {
        std::vector<std::uint8_t> packed, data;
        if (!read_disc_bytes(static_cast<std::uint64_t>(lz.sector) * 2048u, 1024 * 1024, packed)) { why = "could not read the disc"; return false; }
        if (!unpack_ffx_lz(packed.data(), packed.size(), data) || data.size() != 16 + 1024 + n) { why = "not the page this recipe was made for (another version of the disc?)"; return false; }
        add_page(data.data() + 16, data.data() + 1040);
        where.emplace_back(lz.dx, lz.dy);
    }
    for (const auto &[at_indices, at_palette] : d.raw) {
        std::vector<std::uint8_t> indices, palette;
        if (!read_disc_bytes(at_indices, n, indices) || indices.size() != n || !read_disc_bytes(at_palette, 1024, palette) || palette.size() != 1024) {
            why = "could not read the disc";
            return false;
        }
        add_page(palette.data(), indices.data());
        where.emplace_back(0, 0);
    }
    if (pages.empty()) { why = "no pages"; return false; }
    ov.ref.assign(n, 0u);
    for (std::uint32_t y = d.y0; y < d.y1; ++y)
        for (std::uint32_t x = d.x0; x < d.x1; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * d.w + x;
            std::uint32_t best = pages[0][i];
            long best_key = 1L << 20;
            for (std::size_t k = 0; k < pages.size(); ++k) {
                const long px = static_cast<long>(x) + where[k].first, py = static_cast<long>(y) + where[k].second;
                if (px < 0 || py < 0 || px >= static_cast<long>(d.w) || py >= static_cast<long>(d.h)) continue;
                const std::uint32_t c = pages[k][static_cast<std::size_t>(py) * d.w + static_cast<std::size_t>(px)];
                const long key = (c >> 24) == 0 ? -1L : static_cast<long>((c & 255u) + ((c >> 8) & 255u) + ((c >> 16) & 255u));
                if (key < best_key) best_key = key, best = c;
            }
            ov.ref[i] = (best & 0xFFFFFFu) | (255u << 24);
        }
    ov.ref_w = d.w;
    ov.ref_h = d.h;
    // a page with its picture elsewhere gets a copy of the overlay with the reference and the icons moved there
    ov.moved.clear();
    const auto move_picture = [](const std::vector<std::uint32_t> &from, std::uint32_t w, std::uint32_t h, long dx, long dy) {
        std::vector<std::uint32_t> to(from.size(), 0u);
        if (from.size() != static_cast<std::size_t>(w) * h) return to;
        for (long y = 0; y < static_cast<long>(h); ++y)
            for (long x = 0; x < static_cast<long>(w); ++x) {
                const long sx = x - dx, sy = y - dy;
                if (sx >= 0 && sy >= 0 && sx < static_cast<long>(w) && sy < static_cast<long>(h))
                    to[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = from[static_cast<std::size_t>(sy) * w + static_cast<std::size_t>(sx)];
            }
        return to;
    };
    for (std::size_t k = 0; k < where.size(); ++k) {
        const auto [dx, dy] = where[k];
        if (dx == 0 && dy == 0) continue;
        bool known = false;
        for (const auto &m : ov.moved) known |= m->moved_dx == dx && m->moved_dy == dy;
        if (known) continue;
        auto m = std::make_shared<ButtonOverlay>();
        m->moved_dx = dx, m->moved_dy = dy;
        m->ref = move_picture(ov.ref, d.w, d.h, dx, dy);
        m->ref_w = d.w, m->ref_h = d.h;
        m->lo = move_picture(ov.lo, ov.lo_w, ov.lo_h, ov.lo_w ? static_cast<long>(dx) * ov.lo_w / static_cast<long>(d.w) : 0, ov.lo_h ? static_cast<long>(dy) * ov.lo_h / static_cast<long>(d.h) : 0);
        m->lo_w = ov.lo_w, m->lo_h = ov.lo_h;
        m->hd = move_picture(ov.hd, ov.hd_w, ov.hd_h, ov.hd_w ? static_cast<long>(dx) * ov.hd_w / static_cast<long>(d.w) : 0, ov.hd_h ? static_cast<long>(dy) * ov.hd_h / static_cast<long>(d.h) : 0);
        m->hd_w = ov.hd_w, m->hd_h = ov.hd_h;
        m->disc.tried = true;
        ov.moved.push_back(std::move(m));
    }
    return true;
}

// a folder of a PCSX2 pack (its replacements folder, or the folder that has it): every .dds / .png named the PCSX2 way, in subfolders too
// the button icons (ButtonOverlay): PS2_BUTTON_ICONS, else <game dir>/buttons/xbox
void load_button_overlays() {
    g_overlays.clear();
    g_any_overlays.clear();
    g_any_match.clear();
    override_forget_owner(2);
    g_overlay_index.clear();
    if (g_tex_overrides_enabled && !g_pcsx_mode) return;  // this runtime's own packs (textures_index.tsv) have no place for them
    std::string dir = os::env("PS2_BUTTON_ICONS");
    if (dir == "0") return;
    if (dir.empty() && !g_options.game_dir.empty()) dir = os::utf8(os::path(g_options.game_dir) / "buttons" / "xbox");
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(os::path(dir), ec)) return;
    for (std::filesystem::directory_iterator it(os::path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = os::utf8(it->path().filename());
        unsigned long long tex = 0;
        unsigned bits = 0;
        char kind[8] = {};
        const bool any = name.rfind("any-", 0) == 0;
        if (any && ends_with_ci(name, ".find.txt")) {  // how the texture is found without a .ref picture (DiscRef)
            if (std::sscanf(name.c_str() + 4, "%8x", &bits) != 1) continue;
            if (!pcsx_texa(bits & 63u)) bits &= 0x3FFFu;
            DiscRef d;
            if (!read_disc_ref_recipe(os::utf8(it->path()), d)) {
                std::fprintf(stderr, "[gpu] could not read the button icons %s\n", name.c_str());
                continue;
            }
            g_any_overlays[bits].disc = std::move(d);
            g_pcsx_psm[bits & 63u] = true;
            g_pcsx_size[(bits >> 6) & 15u][(bits >> 10) & 15u] = true;
            continue;
        }
        if (!ends_with_ci(name, ".png")) continue;
        if (any ? std::sscanf(name.c_str() + 4, "%8x.%3[1xhdref]", &bits, kind) != 2 : std::sscanf(name.c_str(), "%16llx-%8x.%3[1xhdref]", &tex, &bits, kind) != 3) continue;
        const int which = std::strcmp(kind, "hd") == 0 ? 0 : std::strcmp(kind, "1x") == 0 ? 1 : std::strcmp(kind, "ref") == 0 && any ? 2 : -1;
        if (which < 0) continue;
        if (!pcsx_texa(bits & 63u)) bits &= 0x3FFFu;  // as load_pcsx_pack keeps the names (bit 14, TCC, of the older names is not looked at)
        ButtonOverlay &ov = any ? g_any_overlays[bits] : g_overlays[mix64(tex, bits)];
        std::uint32_t w = 0, h = 0;
        std::vector<std::uint32_t> words;
        if (!decode_png_rgba_ps2(os::utf8(it->path()), w, h, words, true)) {
            std::fprintf(stderr, "[gpu] could not read the button icons %s\n", name.c_str());
            continue;
        }
        (which == 0 ? ov.hd : which == 1 ? ov.lo : ov.ref) = std::move(words);
        (which == 0 ? ov.hd_w : which == 1 ? ov.lo_w : ov.ref_w) = w;
        (which == 0 ? ov.hd_h : which == 1 ? ov.lo_h : ov.ref_h) = h;
        g_pcsx_psm[bits & 63u] = true;
        g_pcsx_size[(bits >> 6) & 15u][(bits >> 10) & 15u] = true;
    }
    if (g_overlays.empty() && g_any_overlays.empty()) return;
    if (os::env("PS2_ICONS") == "xbox") ps2::set_button_icons(1);  // (runs without a window: the window picks them, keys.ini "icons")
    if (!g_pcsx_mode) {
        g_pcsx_mode = true;
        g_tex_overrides_enabled = true;
        if (g_state_vram_1x.size() < kMemorySize) g_state_vram_1x.assign(kMemorySize, 0);
        if (g_dump_clut.size() < kClutSlots) g_dump_clut.assign(kClutSlots, {});
        if (const char *v = std::getenv("PS2_TEX_LOG")) g_pcsx_log = static_cast<unsigned>(std::atoi(v));
    }
    std::fprintf(stderr, "[gpu] button icons for %zu textures (and %zu pictures found by their texels) from %s (shown when the icons are Xbox)\n", g_overlays.size(),
                 g_any_overlays.size(), dir.c_str());
}

std::size_t load_pcsx_pack(std::filesystem::path dir) {
    std::error_code ec;
    if (std::filesystem::is_directory(dir / "replacements", ec)) dir /= "replacements";
    std::size_t count = 0;
    for (std::filesystem::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = os::utf8(it->path().filename());
        if (!ends_with_ci(name, ".dds") && !ends_with_ci(name, ".png")) continue;
        PcsxName n;
        if (!parse_pcsx_name(name, n)) continue;
        const std::uint32_t psm = n.bits & 63u;
        const bool pal = pcsx_palette(psm);
        if (!pal) n.clut = 0;
        if (!pcsx_texa(psm)) n.bits &= 0x3FFFu;
        auto [e, added] = g_pcsx_index.try_emplace(n);
        if (!added) continue;  // the first file of a name is used
        e->second.path = os::utf8(it->path());
        g_pcsx_psm[psm] = true;
        g_pcsx_size[(n.bits >> 6) & 15u][(n.bits >> 10) & 15u] = true;
        ++count;
    }
    if (count) {
        g_pcsx_root = os::utf8(dir);
        g_pcsx_mode = true;
        g_tex_overrides_enabled = true;
        if (g_state_vram_1x.size() < kMemorySize) g_state_vram_1x.assign(kMemorySize, 0);
        if (g_dump_clut.size() < kClutSlots) g_dump_clut.assign(kClutSlots, {});
        if (const char *v = std::getenv("PS2_TEX_LOG")) g_pcsx_log = static_cast<unsigned>(std::atoi(v));
        std::fprintf(stderr, "[gpu] HD texture pack made for PCSX2: %zu textures in %s\n", count, os::utf8(dir).c_str());
    }
    return count;
}
std::uint32_t resolve_tex_override(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    if (!g_tex_overrides_enabled) return 0xFFFFFFFFu;
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    if (tw > 10 || th > 10 || !g_tex_size_in_index[tw][th]) return 0xFFFFFFFFu;
    if (rendered(pages(w[12], w[13], w[14], 0, 0, static_cast<int>(base_w) - 1, static_cast<int>(base_h) - 1))) return 0xFFFFFFFFu;
    const std::uint64_t base_key = lookup_drawn_tex_key(w, base_w, base_h);
    if (!base_key || base_key == 1ull) return 0xFFFFFFFFu;
    const std::uint64_t pal_key = clut_tex_key(w, base_key);
    auto it = g_tex_index.find(pal_key);
    if (it == g_tex_index.end() && pal_key != base_key) it = g_tex_index.find(base_key);
    if (it == g_tex_index.end()) return 0xFFFFFFFFu;
    TexIndexEntry &e = it->second;
    if (!e.tracked) {
        e.tracked = true;
        g_tracked_tex_keys.push_back(it->first);
        check_tex_entry_stat(e);
    }
    if (!e.modified || base_w != e.orig_w || base_h != e.orig_h) return 0xFFFFFFFFu;
    if (!e.dirty && e.cached_dec != 0xFFFFFFFFu) {
        e.used = g_submits;
        return e.cached_dec;
    }
    if (e.png && e.png->state.load(std::memory_order_acquire) != 0 &&
        (e.png->path != e.active_path || e.png->size != e.disk_size || e.png->mtime_sec != e.disk_mtime_sec))
        forget_png(e);  // the file changed: decode it again
    if (!e.png) {
        ask_png(e);
        return 0xFFFFFFFFu;  // the game's own texture until the picture is decoded
    }
    const int ready = e.png->state.load(std::memory_order_acquire);
    if (ready == 0) return 0xFFFFFFFFu;
    if (ready == 2) {
        e.dirty = false;
        e.modified = false;  // a .png that cannot be read is not tried again
        return 0xFFFFFFFFu;
    }
    const std::uint32_t png_w = e.png->w, png_h = e.png->h;
    const std::vector<std::uint32_t> &words = e.png->words;

    std::uint32_t hd_shift = 0;
    if (png_w == base_w * 2 && png_h == base_h * 2) hd_shift = 1;
    else if (png_w == base_w * 4 && png_h == base_h * 4) hd_shift = 2;
    else if (png_w == base_w * 8 && png_h == base_h * 8) hd_shift = 3;
    else if (png_w != base_w || png_h != base_h) {
        e.dirty = false;
        return 0xFFFFFFFFu;
    }

    const auto word_count = static_cast<std::uint32_t>(words.size());
    const std::uint32_t dec_offset = override_place(word_count, &e.cached_dec, &e.used, 0);
    if (dec_offset == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    wgpuQueueWriteBuffer(g_queue, g_decoded, static_cast<std::uint64_t>(dec_offset) * 4, words.data(), static_cast<std::uint64_t>(word_count) * 4);
    e.cached_dec = dec_offset | (hd_shift << 28);
    e.dirty = false;
    if (!e.said) {
        e.said = true;
        std::fprintf(stderr, "[gpu] loaded live %ux .png texture override: %s (%ux%u)\n", 1u << hd_shift, e.active_path.c_str(), png_w, png_h);
    }
    keep_png(e);
    e.used = g_submits;
    return e.cached_dec;
}

// (diagnostic) PS2_TEX_MISS_DUMP=<dir>: each texture the pack does not name (and, with -hit in the name, each one it names), once, as
// <name>-tbp<tbp>.png (the texture as drawn) and .bin (the texels as palette indices, or RGBA32, then the 512 palette entries as RGBA32):
// to find a texture in the pack by its picture (_claude/find_tex.py) and to compare two copies of one texture
void dump_pcsx_texture(const std::uint32_t *w, const PcsxName &name, std::uint32_t base_w, std::uint32_t base_h, const char *tag) {
    static const std::string miss_dir = os::env("PS2_TEX_MISS_DUMP");
    static std::unordered_set<std::uint64_t> miss_dumped;
    if (miss_dir.empty() || !name.tex || miss_dumped.size() >= 2048 || base_w > 1024 || base_h > 1024) return;
    if (!miss_dumped.insert(mix64(PcsxNameHash{}(name), static_cast<std::uint64_t>(*tag))).second) return;
    const std::uint32_t psm = w[14];
    char stem[160];
    std::snprintf(stem, sizeof stem, "%llx-%llx-r%ux%u-%08x-tbp%x%s", static_cast<unsigned long long>(name.tex), static_cast<unsigned long long>(name.clut),
                  name.rw, name.rh, name.bits, w[12], tag);
    const std::uint32_t *tf = w + 25;
    const bool pal = pcsx_palette(psm);
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(base_w) * base_h * 4), raw;
    for (std::uint32_t y = 0; y < base_h; ++y)
        for (std::uint32_t x = 0; x < base_w; ++x) {
            const std::uint32_t t = read_pixel_1x(tf, x, y), c = convert_texel_1x(w, t);
            const std::size_t i = (static_cast<std::size_t>(y) * base_w + x) * 4;
            rgba[i] = c & 255u, rgba[i + 1] = (c >> 8) & 255u, rgba[i + 2] = (c >> 16) & 255u;
            rgba[i + 3] = (c >> 24) >= 128u ? 255u : static_cast<std::uint8_t>((c >> 24) << 1);
            if (pal) raw.push_back(static_cast<std::uint8_t>(t));
            else for (int k = 0; k < 4; ++k) raw.push_back(static_cast<std::uint8_t>(c >> (8 * k)));
        }
    if (pal && g_dump_clut.size() >= kClutSlots) {
        const auto &slot = g_dump_clut[w[22] % kClutSlots];
        for (std::uint32_t k = 0; k < kClutEntries; ++k)
            for (int b = 0; b < 4; ++b) raw.push_back(static_cast<std::uint8_t>(slot[k] >> (8 * b)));
    }
    const std::string base = os::utf8(os::path(miss_dir) / stem);
    write_png_rgba(base + ".png", base_w, base_h, rgba.data());
    if (FILE *o = std::fopen((base + ".bin").c_str(), "wb")) { std::fwrite(raw.data(), 1, raw.size(), o); std::fclose(o); }
    std::fprintf(stderr, "[gpu] texture dumped: %s (psm %x cpsm %x csa %u clut slot %u, frame %llu)\n", stem, psm, w[16], w[17], w[22],
                 static_cast<unsigned long long>(ps2::frames_run()));
}

// ---- A texture the pack does not name, found in it by its picture ----
// A game can keep one picture in VRAM in more than one way: Final Fantasy X's starry sky on the S.S. Winno at night is the same 256 x 256
// picture at tbp 3c00 (in the pack, e4e2064f0ef8d73-a1c3d6989407c853) and at tbp 3300 with other palette indices and a palette a little
// different (19a5d4bad0544945-d1c1bb90966d6a68, in no pack: PCSX2 names it by those bytes). The names differ, the picture does not. So when a
// texture's name is not in the pack, the pack's pictures of the same format and size are compared with it: each one is made small
// (32 x 32 cells, the mean RGBA of each), once, on a thread of its own, and kept on disk (the temp folder: ps2-hd-looks/<pack>-32.bin, by file
// name, size and time); the texture is made small the same way, and the closest picture is used when it is close (a mean difference of
// kLookClose at most, per channel, 0-255; a font of FFX in another colour was 4.3 from the white one) and clearly closer than any other (the next kLookRatio times as far, and kLookGap further;
// with 16 x 16 cells the sky's next was another starry sky, 4.1 to 2.3: too close to tell).
// Only whole textures (no region) and pictures that are not flat. PS2_TEX_LOOK=0 turns it off; the log says each picture found this way.
constexpr double kLookClose = 4.0, kLookRatio = 1.5, kLookGap = 1.5;
constexpr std::uint32_t kLookCells = 32;  // a side of the small picture
using LookThumb = std::array<std::uint8_t, kLookCells * kLookCells * 4>;  // R G B A of each cell
template <class Texel>
void look_thumb(std::uint32_t w, std::uint32_t h, Texel texel, LookThumb &t) {
    const std::uint32_t cw = w / kLookCells, ch = h / kLookCells;
    for (std::uint32_t cy = 0; cy < kLookCells; ++cy)
        for (std::uint32_t cx = 0; cx < kLookCells; ++cx) {
            std::uint64_t sum[4] = {};
            for (std::uint32_t y = cy * ch; y < (cy + 1) * ch; ++y)
                for (std::uint32_t x = cx * cw; x < (cx + 1) * cw; ++x) {
                    const std::uint32_t c = texel(x, y);
                    for (int k = 0; k < 4; ++k) sum[k] += (c >> (8 * k)) & 255u;
                }
            for (int k = 0; k < 4; ++k) t[(cy * kLookCells + cx) * 4 + k] = static_cast<std::uint8_t>((sum[k] + cw * ch / 2) / (cw * ch));
        }
}
struct LookItem {
    PcsxName name;
    LookThumb thumb;
};
struct LookGroup {
    std::atomic<int> state{0};  // 0 not asked, 1 being made, 2 ready
    std::vector<LookItem> items;  // written by the thread until state 2, then only read
};
// (the thread may still be at work when the program ends: what it touches is never destroyed, and it stops at the next file)
std::unordered_map<std::uint32_t, LookGroup *> g_look_groups;  // by format and size (PcsxName::bits); only the game's thread
struct LookJob {
    LookGroup *group = nullptr;
    std::string root;
    std::vector<std::pair<PcsxName, std::string>> files;
};
std::mutex &g_look_lock = *new std::mutex;
std::deque<LookJob> &g_look_jobs = *new std::deque<LookJob>;
bool g_look_thread = false;
std::atomic<bool> g_look_quit{false};
struct LookMiss {
    PcsxEntry *found = nullptr;
};
std::unordered_map<PcsxName, LookMiss, PcsxNameHash> g_look_misses;  // the names looked for (once each)

void look_worker(std::string root) {
    std::unordered_map<std::string, std::pair<std::pair<std::uint64_t, std::uint64_t>, std::pair<bool, LookThumb>>> known;  // file name: (size, time), thumb
    std::error_code ec;
    const std::filesystem::path folder = std::filesystem::temp_directory_path(ec) / "ps2-hd-looks";
    std::filesystem::create_directories(folder, ec);
    char hex[24];
    std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(XXH3_64bits(root.data(), root.size())));
    const std::filesystem::path cache = folder / (std::string(hex) + "-" + std::to_string(kLookCells) + ".bin");
    {  // records: u16 name length, name, u64 size, u64 time, u8 ok, the small picture
        std::ifstream in(cache, std::ios::binary);
        for (;;) {
            std::uint16_t len = 0;
            if (!in.read(reinterpret_cast<char *>(&len), 2) || !len) break;
            std::string name(len, '\0');
            std::uint64_t size = 0, time = 0;
            std::uint8_t ok = 0;
            LookThumb t{};
            if (!in.read(name.data(), len) || !in.read(reinterpret_cast<char *>(&size), 8) || !in.read(reinterpret_cast<char *>(&time), 8) ||
                !in.read(reinterpret_cast<char *>(&ok), 1) || !in.read(reinterpret_cast<char *>(t.data()), t.size()))
                break;
            known[name] = {{size, time}, {ok != 0, t}};
        }
    }
    for (;;) {
        LookJob job;
        {
            std::lock_guard<std::mutex> hold(g_look_lock);
            if (g_look_jobs.empty()) {
                g_look_thread = false;
                return;
            }
            job = std::move(g_look_jobs.front());
            g_look_jobs.pop_front();
        }
        std::ofstream out(cache, std::ios::binary | std::ios::app);
        const auto t0 = std::chrono::steady_clock::now();
        std::size_t made = 0;
        for (auto &[name, path] : job.files) {
            if (g_look_quit.load(std::memory_order_relaxed)) return;
            const std::filesystem::path p = os::path(path);
            const std::string file = os::utf8(p.filename());
            const std::uint64_t size = static_cast<std::uint64_t>(std::filesystem::file_size(p, ec));
            const auto wt = std::filesystem::last_write_time(p, ec);
            const std::uint64_t time = static_cast<std::uint64_t>(wt.time_since_epoch().count());
            auto k = known.find(file);
            if (k == known.end() || k->second.first != std::make_pair(size, time)) {
                std::uint32_t w = 0, h = 0;
                std::vector<std::uint32_t> words;
                bool ok = ends_with_ci(path, ".dds") ? decode_dds_rgba(path, w, h, words) : decode_png_rgba_ps2(path, w, h, words, true);
                ok = ok && w >= kLookCells && h >= kLookCells && w % kLookCells == 0 && h % kLookCells == 0;
                LookThumb t{};
                if (ok) look_thumb(w, h, [&](std::uint32_t x, std::uint32_t y) { return words[static_cast<std::size_t>(y) * w + x]; }, t);
                k = known.insert_or_assign(file, std::make_pair(std::make_pair(size, time), std::make_pair(ok, t))).first;
                const std::uint16_t len = static_cast<std::uint16_t>(std::min<std::size_t>(file.size(), 65535));
                const std::uint8_t okb = ok ? 1 : 0;
                out.write(reinterpret_cast<const char *>(&len), 2);
                out.write(file.data(), len);
                out.write(reinterpret_cast<const char *>(&size), 8);
                out.write(reinterpret_cast<const char *>(&time), 8);
                out.write(reinterpret_cast<const char *>(&okb), 1);
                out.write(reinterpret_cast<const char *>(t.data()), t.size());
                if (++made % 64 == 0) out.flush();
            }
            if (k->second.second.first) job.group->items.push_back({name, k->second.second.second});
        }
        out.close();
        if (g_pcsx_log)
            std::fprintf(stderr, "[gpu] HD pictures to look in: %zu (%zu made now, %.1f s)\n", job.group->items.size(), made,
                         std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        job.group->state.store(2, std::memory_order_release);
    }
}

PcsxEntry *look_up_by_picture(const std::uint32_t *w, const PcsxName &name, std::uint32_t base_w, std::uint32_t base_h) {
    static const bool off = os::env("PS2_TEX_LOOK") == "0";
    if (off || g_pcsx_index.empty() || !name.tex) return nullptr;
    if ((name.rw && name.rw != base_w) || (name.rh && name.rh != base_h)) return nullptr;  // a region: another part of the picture
    if (base_w < kLookCells || base_h < kLookCells || base_w % kLookCells || base_h % kLookCells || base_w > 1024 || base_h > 1024) return nullptr;
    auto m = g_look_misses.find(name);
    if (m != g_look_misses.end()) return m->second.found;
    LookGroup *&slot = g_look_groups[name.bits];
    if (!slot) slot = new LookGroup;
    LookGroup &group = *slot;
    const int state = group.state.load(std::memory_order_acquire);
    if (state == 0) {  // the pack's pictures of this format and size, made small on the thread
        std::vector<std::pair<PcsxName, std::string>> files;
        for (const auto &kv : g_pcsx_index)
            if (kv.first.bits == name.bits && (!kv.first.rw || kv.first.rw == base_w) && (!kv.first.rh || kv.first.rh == base_h) && !kv.second.path.empty())
                files.emplace_back(kv.first, kv.second.path);
        group.state.store(1, std::memory_order_release);
#ifdef __EMSCRIPTEN__
        group.state.store(2, std::memory_order_release);
        return nullptr;
#else
        std::lock_guard<std::mutex> hold(g_look_lock);
        g_look_jobs.push_back({&group, g_pcsx_root, std::move(files)});
        if (!g_look_thread) {
            g_look_thread = true;
            static const bool once = [] { std::atexit([] { g_look_quit.store(true); }); return true; }();
            (void)once;
            std::thread(look_worker, g_pcsx_root).detach();
        }
        return nullptr;
#endif
    }
    if (state != 2) return nullptr;  // (the texture stays as it is until then)
    if (g_look_misses.size() >= 8192) return nullptr;
    LookMiss &miss = g_look_misses[name];
    const std::uint32_t *tf = w + 25;
    LookThumb t{};
    look_thumb(base_w, base_h, [&](std::uint32_t x, std::uint32_t y) { return convert_texel_1x(w, read_pixel_1x(tf, x, y)); }, t);
    double mean = 0, var = 0;  // a flat picture is like too many others
    const std::size_t cells = kLookCells * kLookCells;
    for (std::size_t c = 0; c < cells; ++c) mean += t[c * 4] + t[c * 4 + 1] + t[c * 4 + 2];
    mean /= cells * 3.0;
    for (std::size_t c = 0; c < cells; ++c)
        for (int k = 0; k < 3; ++k) var += (t[c * 4 + k] - mean) * (t[c * 4 + k] - mean);
    if (var / (cells * 3.0) < 2.0) return nullptr;
    double best = 1e9, next = 1e9;
    const LookItem *pick = nullptr;
    // a palette the pack has for this format: only its pictures (the same texels in other colours, such as a font's, are other pictures)
    bool same_clut = false;
    if (name.clut)
        for (const LookItem &it : group.items) same_clut |= it.name.clut == name.clut;
    for (const LookItem &it : group.items) {
        if ((it.name.tex == name.tex && it.name.clut == name.clut) || (same_clut && it.name.clut != name.clut)) continue;
        int sum = 0;
        for (std::size_t i = 0; i < t.size(); ++i) sum += std::abs(static_cast<int>(t[i]) - static_cast<int>(it.thumb[i]));
        const double d = static_cast<double>(sum) / t.size();
        if (d < best) next = best, best = d, pick = &it;
        else if (d < next) next = d;
    }
    const bool yes = pick && best <= kLookClose && next >= best * kLookRatio && next >= best + kLookGap;
    if (g_pcsx_log)
        std::fprintf(stderr, "[gpu] %s by its picture: %llx-%llx-%08x (tbp %x) %s %llx-%llx (difference %.1f, the next %.1f, of %zu)\n",
                     yes ? "HD texture found" : "HD texture not found", static_cast<unsigned long long>(name.tex), static_cast<unsigned long long>(name.clut),
                     name.bits, w[12], yes ? "as" : "closest", pick ? static_cast<unsigned long long>(pick->name.tex) : 0ull,
                     pick ? static_cast<unsigned long long>(pick->name.clut) : 0ull, best, next, group.items.size());
    if (!yes) return nullptr;
    auto src = g_pcsx_index.find(pick->name);
    if (src == g_pcsx_index.end()) return nullptr;
    const std::string path = src->second.path;
    PcsxEntry &alias = g_pcsx_index[name];  // (references into the map stay valid when it grows)
    alias.path = path;
    miss.found = &alias;
    return miss.found;
}

// The override of a textured draw from a PCSX2 pack (load_pcsx_pack), as resolve_tex_override does for this runtime's own packs.
std::uint32_t resolve_pcsx_override(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    const std::uint32_t psm = w[14], tw = w[15] & 0xFFu, th = w[15] >> 8;
    if (psm >= 64 || !g_pcsx_psm[psm] || tw > 15 || th > 15 || !g_pcsx_size[tw][th]) return 0xFFFFFFFFu;
    const Range texels = pages(w[12], w[13], w[14], 0, 0, static_cast<int>(base_w) - 1, static_cast<int>(base_h) - 1);
    const bool flat_high = high_texture_flat(w[14], texels);  // in the high bytes of a buffer drawn in 24 bits: read as uploaded
    if (rendered(texels) && !flat_high) {
        // always in the log while an HD pack is in use (once per place and format, at most 300 lines): a texture that looks pixelated
        // can be told from a texture the pack lacks (a texture here is drawn by the GS, or its pages are wrongly counted as drawn)
        if (!g_pcsx_index.empty()) {
            static std::unordered_set<std::uint64_t> told;
            if (told.size() < 300 && told.insert(mix64(mix64(w[12], w[14]), w[15])).second)
                std::fprintf(stderr, "[gpu] HD not looked up, the texture's pages were drawn: tbp %x tbw %u psm %x %ux%u (frame %llu)\n", w[12], w[13], w[14], base_w, base_h,
                             static_cast<unsigned long long>(ps2::frames_run()));
        }
        return 0xFFFFFFFFu;
    }
    std::uint64_t ident = 0;
    const bool known = texture_id(w, ident);  // (the identities do not follow the high bytes: those textures are hashed each time)
    if (!known && !flat_high && g_pcsx_log >= 2) {
        static std::unordered_set<std::uint64_t> told;
        if (told.size() < 4096 && told.insert(mix64(mix64(w[12], w[14]), w[15])).second)
            std::fprintf(stderr, "[gpu] HD not looked up, no identity: tbp %x tbw %u psm %x %ux%u (frame %llu)\n", w[12], w[13], w[14], base_w, base_h,
                         static_cast<unsigned long long>(ps2::frames_run()));
    }
    if (!known && !flat_high) return 0xFFFFFFFFu;
    // the region as PCSX2 makes it now, then (when that name is not in the pack) as it made it in 2023
    // and, last, the region cut to the texture's size: a REGION_CLAMP wider or taller than the texture reads it whole on that side
    // (FFX's help bar draws its button icons, T4 256 x 128 at tbp 3dc0, with u 0-511 v 0-415: with no name tried, neither the pack's
    // picture nor our Xbox icons went on)
    const auto cut_region = [&](std::uint64_t r) {
        std::uint64_t out = 0;
        const std::uint32_t lo_x = r & 0xFFFFu, hi_x = (r >> 16) & 0xFFFFu, lo_y = (r >> 32) & 0xFFFFu, hi_y = (r >> 48) & 0xFFFFu;
        if (static_cast<std::uint32_t>(r)) {
            const std::uint32_t e = std::min(hi_x, base_w);
            if (lo_x < e && !(lo_x == 0 && e == base_w)) out |= lo_x | (static_cast<std::uint64_t>(e) << 16);
        }
        if (r >> 32) {
            const std::uint32_t e = std::min(hi_y, base_h);
            if (lo_y < e && !(lo_y == 0 && e == base_h)) out |= (static_cast<std::uint64_t>(lo_y) << 32) | (static_cast<std::uint64_t>(e) << 48);
        }
        return out;
    };
    const std::uint64_t regions[3] = {pcsx_region(w), pcsx_region_legacy(w), cut_region(pcsx_region(w))};
    std::uint64_t region = 0;
    bool has_x = false, has_y = false;
    std::uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    PcsxName name;
    auto it = g_pcsx_index.end();
    for (int k = 0; k < 3 && it == g_pcsx_index.end(); ++k) {
        if ((k == 1 && regions[1] == regions[0]) || (k == 2 && (regions[2] == regions[0] || regions[2] == regions[1]))) continue;
        region = regions[k];
        has_x = static_cast<std::uint32_t>(region) != 0, has_y = (region >> 32) != 0;
        x0 = has_x ? region & 0xFFFFu : 0, x1 = has_x ? (region >> 16) & 0xFFFFu : base_w;
        y0 = has_y ? (region >> 32) & 0xFFFFu : 0, y1 = has_y ? (region >> 48) & 0xFFFFu : base_h;
        if (x1 > base_w || y1 > base_h || x0 >= x1 || y0 >= y1) continue;  // a region past the texture's size (PCSX2's "fixed TEX0")
        name.bits = pcsx_bits(w);
        name.rw = has_x ? x1 - x0 : 0;
        name.rh = has_y ? y1 - y0 : 0;
        if (known) {
            const std::uint64_t memo = mix64(mix64(ident, region), name.bits);
            auto hit = g_pcsx_tex_hash.find(memo);
            if (hit == g_pcsx_tex_hash.end()) {
                if (g_pcsx_tex_hash.size() >= 65536) g_pcsx_tex_hash.clear();
                hit = g_pcsx_tex_hash.emplace(memo, pcsx_texture_hash(w, region)).first;
            }
            name.tex = hit->second;
        } else {
            name.tex = pcsx_texture_hash(w, region);
        }
        name.clut = pcsx_palette(psm) ? pcsx_clut_hash(w) : 0;
        it = g_pcsx_index.find(name);
        if (it == g_pcsx_index.end() && (psm == 0x1Bu || psm == 0x24u || psm == 0x2Cu)) {
            // some PCSX2 dumps name the textures in the high bytes (8H, 4HL, 4HH) as PSMT8 / PSMT4, with the same hashes
            PcsxName alt = name;
            alt.bits = (name.bits & ~0x3Fu) | (psm == 0x1Bu ? 0x13u : 0x14u);
            auto found = g_pcsx_index.find(alt);
            if (found != g_pcsx_index.end()) name = alt, it = found;
        }
        // a name our button icons know stops the search too (without the pack, the last name tried would be another region's)
        if (it == g_pcsx_index.end() && !g_overlays.empty() && ps2::button_icons() == 1 && g_overlays.count(mix64(name.tex, name.bits))) break;
    }
    PcsxEntry *found = it == g_pcsx_index.end() ? nullptr : &it->second;
    const ButtonOverlay *overlay = nullptr;
    if (!g_overlays.empty() || !g_any_overlays.empty()) {
        const std::uint32_t layout = ps2::button_icons();
        if (layout != g_overlay_layout) {  // another layout: the pictures made with the icons go
            for (auto &kv : g_overlay_index) forget_png(kv.second);
            override_forget_owner(2);
            g_overlay_index.clear();
            g_overlay_layout = layout;
        }
        if (layout == 1 && name.tex) {
            auto o = g_overlays.find(mix64(name.tex, name.bits));
            if (o != g_overlays.end()) overlay = &o->second;
            else if (auto a = g_any_overlays.find(name.bits); a != g_any_overlays.end()) {
                auto m = g_any_match.find(name);
                if (m == g_any_match.end()) {
                    if (g_any_match.size() >= 4096) g_any_match.clear();
                    ButtonOverlay &ov = a->second;
                    if (ov.ref.empty() && ov.disc.by_indices) {
                        const DiscRef &d = ov.disc;
                        bool yes = d.w == base_w && d.h == base_h && x0 == 0 && y0 == 0 && x1 == base_w && y1 == base_h;
                        std::uint64_t h = 0xCBF29CE484222325ull;
                        if (yes) {
                            const std::uint32_t *tf = w + 25;
                            for (std::uint32_t y = d.y0; y < d.y1; ++y)
                                for (std::uint32_t x = d.x0; x < d.x1; ++x) h = (h ^ (read_pixel_1x(tf, x, y) & 255u)) * 0x100000001B3ull;
                            yes = h == d.index_hash;
                        }
                        if (g_pcsx_log >= 2)
                            std::fprintf(stderr, "[gpu] button icons any-%08x %s %llx (indices %016llx)\n", name.bits, yes ? "go on" : "do not go on",
                                         static_cast<unsigned long long>(name.tex), static_cast<unsigned long long>(h));
                        m = g_any_match.emplace(name, yes ? &ov : nullptr).first;
                    }
                    if (m == g_any_match.end()) {  // found by a .ref picture (a file, or made from the disc)
                        if (ov.ref.empty() && !ov.disc.tried && (!ov.disc.lz.empty() || !ov.disc.raw.empty())) {
                            std::string why;
                            if (make_disc_ref(ov, why))
                                std::fprintf(stderr, "[gpu] button icons any-%08x: reference made from the disc (%zu pages)\n", name.bits, ov.disc.lz.size() + ov.disc.raw.size());
                            else std::fprintf(stderr, "[gpu] button icons any-%08x: no reference from the disc (%s): these icons stay off\n", name.bits, why.c_str());
                        }
                        // the texture must be the picture, whole: at least 93% of .ref's texels, and 97% of its texels that are not black (a dark
                        // picture of the screen, 73%, passed a looser test on 2026-12-13 and the pad was drawn over the game)
                        const auto test = [&](const ButtonOverlay &o) {
                            std::uint64_t in_ref = 0, same = 0, lit = 0, lit_same = 0;
                            if (o.ref_w == base_w && o.ref_h == base_h && x0 == 0 && y0 == 0 && x1 == base_w && y1 == base_h) {
                                const std::uint32_t *tf = w + 25;
                                for (std::uint32_t y = 0; y < base_h; ++y)
                                    for (std::uint32_t x = 0; x < base_w; ++x) {
                                        const std::uint32_t r = o.ref[static_cast<std::size_t>(y) * base_w + x];
                                        if (!(r >> 24)) continue;
                                        ++in_ref;
                                        const bool alike = near_ref(convert_texel_1x(w, read_pixel_1x(tf, x, y)), r);
                                        same += alike;
                                        const std::uint32_t top = std::max({r & 255u, (r >> 8) & 255u, (r >> 16) & 255u});
                                        if (top > kRefTolerance) ++lit, lit_same += alike;
                                    }
                            }
                            const bool yes = in_ref && lit >= in_ref / 8 && same * 100 >= in_ref * 93 && lit_same * 100 >= lit * 97;  // (the help pages: 97% and 99%)
                            if (g_pcsx_log >= 2) {
                                char moved[48] = "";
                                if (o.moved_dx || o.moved_dy) std::snprintf(moved, sizeof moved, " with the picture moved %+d,%+d", o.moved_dx, o.moved_dy);
                                std::fprintf(stderr, "[gpu] button icons any-%08x %s %llx%s (%llu of %llu texels as drawn for them, %llu of %llu not black)\n", name.bits,
                                             yes ? "go on" : "do not go on", static_cast<unsigned long long>(name.tex), moved, static_cast<unsigned long long>(same),
                                             static_cast<unsigned long long>(in_ref), static_cast<unsigned long long>(lit_same), static_cast<unsigned long long>(lit));
                            }
                            return yes;
                        };
                        const ButtonOverlay *hit = test(ov) ? &ov : nullptr;
                        for (const auto &moved : ov.moved)
                            if (!hit && test(*moved)) hit = moved.get();
                        m = g_any_match.emplace(name, hit).first;
                    }
                }
                overlay = m->second;
            }
            if (overlay) {
                auto [made, added] = g_overlay_index.try_emplace(name);
                if (added) made->second.path = found ? found->path : std::string();
                found = &made->second;
            }
        }
    }
    if (!found && !overlay) found = look_up_by_picture(w, name, base_w, base_h);
    if (!found) {
        dump_pcsx_texture(w, name, base_w, base_h, "");
        if (g_pcsx_log >= 2 && name.tex && !g_pcsx_index.empty() && g_pcsx_missed.size() < 4096 && g_pcsx_missed.insert(PcsxNameHash{}(name)).second)
            std::fprintf(stderr, "[gpu] not in the pack: %llx-%llx-r%ux%u-%08x (tbp %x tbw %u)\n", static_cast<unsigned long long>(name.tex),
                         static_cast<unsigned long long>(name.clut), name.rw, name.rh, name.bits, w[12], w[13]);
        return 0xFFFFFFFFu;
    }
    PcsxEntry &e = *found;
    dump_pcsx_texture(w, name, base_w, base_h, "-hit");
    if (e.failed) return 0xFFFFFFFFu;
    const std::uint32_t made_for = x0 | (y0 << 16);
    if (e.cached_dec != 0xFFFFFFFFu && e.made_for == made_for) {
        e.used = g_submits;
        return e.cached_dec;
    }
    if (e.png && e.made_for != made_for) {
        forget_png(e);
        e.cached_dec = 0xFFFFFFFFu;
    }
    if (!e.png) {
        auto fit = std::make_shared<PcsxFit>();
        fit->base_w = base_w, fit->base_h = base_h, fit->x0 = x0, fit->y0 = y0, fit->x1 = x1, fit->y1 = y1;
        fit->overlay = overlay;
        if (has_x || has_y || overlay) {  // the game's own texels around the region (or all of them, under the icons)
            fit->orig.resize(static_cast<std::size_t>(base_w) * base_h);
            const std::uint32_t *tf = w + 25;
            for (std::uint32_t y = 0; y < base_h; ++y)
                for (std::uint32_t x = 0; x < base_w; ++x) fit->orig[static_cast<std::size_t>(y) * base_w + x] = convert_texel_1x(w, read_pixel_1x(tf, x, y));
        }
        e.png = std::make_shared<DecodedPng>();
        e.made_for = made_for;
        queue_png({e.path, e.png, fit});
        return 0xFFFFFFFFu;  // the game's own texture until the picture is ready
    }
    const int ready = e.png->state.load(std::memory_order_acquire);
    if (ready == 0) return 0xFFFFFFFFu;
    if (ready == 2) {
        e.failed = true;
        forget_png(e);
        return 0xFFFFFFFFu;
    }
    const std::uint32_t png_w = e.png->w;
    std::uint32_t hd_shift = 0;
    while (hd_shift < 3 && (base_w << hd_shift) < png_w) ++hd_shift;
    const auto word_count = static_cast<std::uint32_t>(e.png->words.size());
    const std::uint32_t dec_offset = override_place(word_count, &e.cached_dec, &e.used, overlay ? 2 : 1);
    if (dec_offset == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    wgpuQueueWriteBuffer(g_queue, g_decoded, static_cast<std::uint64_t>(dec_offset) * 4, e.png->words.data(), static_cast<std::uint64_t>(word_count) * 4);
    e.cached_dec = dec_offset | (hd_shift << 28);
    if (!e.said) {
        e.said = true;
        ++g_pcsx_found;
        if (g_pcsx_log)
            std::fprintf(stderr, "[gpu] HD texture %u: %s%s on %ux%u%s (%ux) (tbp %x, region %u-%u x %u-%u, picture %ux%u)\n", g_pcsx_found,
                         e.path.empty() ? "the game's texture" : e.path.c_str(), overlay ? " with our button icons" : "", base_w, base_h,
                         (has_x || has_y) ? " (region)" : "", 1u << hd_shift, w[12], x0, x1, y0, y1, e.png->w, e.png->h);
    }
    keep_png(e);
    e.used = g_submits;
    return e.cached_dec;
}

struct Decode {
    std::uint32_t setup, offset, words;
};
std::vector<Decode> g_decodes;   // the decodes this batch dispatches
std::vector<Decode> g_assigned;  // every decoded texture a setup of this batch reads, dispatched or kept, for setups that share it
std::vector<double> g_setup_taps;  // per setup of the batch: pixels in the boxes of its shapes (plan_decodes, filled when first asked)

// A sprite's size in pixels (dx, dy) and in texels (du, dv), as gs.wgsl shade_at works them out
void sprite_size(const std::uint32_t *rec, const std::uint32_t *setup, float &dx, float &dy, float &du, float &dv) {
    const auto word = [rec](int n) { float v; std::memcpy(&v, rec + n, sizeof v); return v; };
    dx = word(6);   // (gs.wgsl shade_at: fat(p + 6), fat(p + 7))
    dy = word(7);
    du = word(18) - word(15);   // vertex_tex(p, 1) - vertex_tex(p, 0): s and t
    dv = word(19) - word(16);
    if (setup[0] & 16u) {   // FST: fixed point, 16 a texel
        du /= 16.0f;
        dv /= 16.0f;
    } else {
        float q = word(20);   // the second corner's q
        if (q == 0.0f) q = 1.0f;
        du = du / q * static_cast<float>(1u << (setup[15] & 0xFFu));
        dv = dv / q * static_cast<float>(1u << (setup[15] >> 8));
    }
}

// A textured sprite that copies an upscaled picture the GS drew one to one (Final Fantasy X's full-screen distortion and glow passes: a
// sprite over the whole screen reading the copy of the frame): its reads go through sample_upscaled, and shade_at's 2D paths (sharp_sprite,
// rt_copy, photo, contours) cannot apply, for they want a picture that is not upscaled or a size that is not exactly the texture's. The
// test is gs.wgsl's own (du, dv as there; `exact` is |du| >= |dx| * 0.999), here with a margin: a sprite near the line keeps the 2D code.
bool upscaled_copy(const std::uint32_t *rec, const std::uint32_t *setup) {
    if (!(rec[1] & kUpscaledSource)) return false;
    float dx, dy, du, dv;
    sprite_size(rec, setup, dx, dy, du, dv);
    return std::fabs(du) >= std::fabs(dx) * 0.9995f && std::fabs(dv) >= std::fabs(dy) * 0.9995f;
}

// PS2_GPU_SPRITE_LOG=<n> (tests): the first n textured sprites from frame PS2_GPU_SPRITE_FRAME on, with their sizes in pixels and
// texels, formats and flags (which of gs.wgsl's sprite paths they can take)
void log_sprite(const std::uint32_t *rec, const std::uint32_t *setup) {
    static int left = std::atoi(os::env("PS2_GPU_SPRITE_LOG").c_str());
    if (left <= 0) return;
    static const unsigned long long from = std::strtoull(os::env("PS2_GPU_SPRITE_FRAME").c_str(), nullptr, 10);
    const unsigned long long frame = static_cast<unsigned long long>(frame_count());
    if (frame < from) return;
    --left;
    float dx, dy, du, dv;
    sprite_size(rec, setup, dx, dy, du, dv);
    std::fprintf(stderr, "[gpu] sprite at frame %llu: %.3f x %.3f pixels, %.3f x %.3f texels (%s, tbp %x tbw %u tpsm %02X %ux%u, dec %08X, flags %04X%s%s%s)\n", frame, dx,
                 dy, du, dv, setup[0] & 16u ? "FST" : "STQ", setup[12], setup[13], setup[14], 1u << (setup[15] & 0xFFu), 1u << (setup[15] >> 8), setup[24], setup[0],
                 rec[1] & kUpscaledSource ? ", upscaled" : "", rec[1] & kRenderedSource ? ", rendered" : "", rec[1] & kSelfShift ? ", self shift" : "");
}

// What the batch has, for the version of the draw program it runs (gs.wgsl V_*): bit 0 a textured setup, 1 a textured sprite, 2 a textured
// triangle with fixed-point texture coordinates, 3 a textured blended triangle, 4 a setup with a decoded or HD texture, 5 a shape that reads
// an upscaled picture, 6 a triangle, 7 a line or a point, 8 a sprite. Kept wide: a bit is clear only when no shape of the batch can take that code
// (lines and points need only bit 0 of the texture bits).
// The parts each shape of the batch needs (raster_variant; bits as there, without 5), for the tile groups (group_tiles)
std::vector<std::uint16_t> g_prim_keys;
bool g_prim_keys_same = true;   // every shape of the batch needs the same parts: one version for all its tiles

std::uint16_t raster_variant(std::uint32_t prims) {
    const Batch &b = g_batch;
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    std::uint32_t key = 0;
    for (std::uint32_t i = 0; i < setups; ++i) {
        const std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u)) continue;
        key |= 1u;
        if (w[24] != 0xFFFFFFFFu) key |= 16u;
    }
    // Bit 5 is always set: the version without the code for upscaled pictures changed the pictures of batches that have none (the
    // distortion of Zanarkand's descent, 21/12: 58% of the samples of 2 in 3 frames, up to 165 of 255, on an RTX 4090, the same
    // logic: the graphics card's compiler rounds the rest of that version otherwise). The other bits leave every picture as it was.
    key |= 32u;
    g_prim_keys.resize(prims);
    g_prim_keys_same = true;
    const std::uint32_t *rec = b.prims.data();
    for (std::uint32_t i = 0; i < prims; ++i, rec += kPrimWords) {
        if (rec[0] >= setups) {   // (never: a record names its batch's setup)
            g_prim_keys_same = true;
            return static_cast<std::uint16_t>(kVariantAll);
        }
        const std::uint32_t kind = rec[1] & kKindMask;
        const std::uint32_t *setup = b.setups.data() + static_cast<std::size_t>(rec[0]) * kSetupWords;
        const std::uint32_t f = setup[0];
        std::uint32_t pk = kind == 0 ? 64u : kind >= 2 ? 128u : 256u;
        if (f & 2u) {
            pk |= 1u | (setup[24] != 0xFFFFFFFFu ? 16u : 0u);
            if (kind == 1) {
                log_sprite(rec, setup);
                if (!upscaled_copy(rec, setup)) pk |= 2u;
            } else if (kind == 0) pk |= (f & 16u ? 4u : 0u) | (f & 8u ? 8u : 0u);
        }
        g_prim_keys[i] = static_cast<std::uint16_t>(pk);
        if (i && pk != g_prim_keys[0]) g_prim_keys_same = false;
        key |= pk;
    }
    key |= variants_keep();
    key &= ~variants_drop();
    return static_cast<std::uint16_t>(key);
}

// Tile groups (21/12 evening): a batch whose shapes need different parts of the draw program (sprites beside triangles, lines, shapes
// with and without a texture) runs each group of its tiles in the version that group's shapes need. A tile draws only the shapes of its
// own list, in their order, and no tile writes another's pixels, so which program draws the next tile changes nothing; each group is its
// own command over the same lists and records, its tiles listed in the arena (prm 10). Final Fantasy X's mixed batches (battle menus and
// effects: triangles, sprites and lines in one batch) ran the whole program on every tile. ON by default since 22/12 (PS2_GPU_TILE_GROUPS=0
// turns it off): on the AMD chip inside a Ryzen at 2x, -13 to -17% in three of nine saves, -2 to -10% in four, -1% in a battle (its big
// effect batch gets 40-50% faster, but most of that time moves to the groups that still need mipmaps). Every group keeps the texture
// code when the batch has it (group_tiles): without it the untextured shapes of a textured batch came out 1 or 2 off in a few samples
// (84 in 15 of 151 frames of Zanarkand's descent); with it, the descent and 15 saves (2x and 4x on the 4090, 2x on the AMD chip) are
// the same to the bit as before.
struct TileGroup {
    std::uint16_t key = 0;
    std::uint32_t count = 0;
    std::vector<std::uint32_t> tiles;
};
std::vector<TileGroup> g_groups;
std::vector<std::uint16_t> g_tile_keys;
bool tile_groups_on() { static const bool on = [] { const char *v = std::getenv("PS2_GPU_TILE_GROUPS"); return !v || std::string(v) != "0"; }(); return on; }
constexpr std::uint32_t kGroupMinTiles = 64;   // a smaller batch is not worth more commands
constexpr std::size_t kMaxGroups = 4;          // the biggest three keys on their own, the rest in one group with all their parts

// The groups of a batch whose lists are at `tile_offset` of the arena (without strips); false: one command for the batch, as before
bool group_tiles(std::uint32_t tile_offset, const tiles::Lists &lists, std::uint16_t variant) {
    g_groups.clear();
    const std::uint32_t *table = g_arena.data() + tile_offset;
    const std::uint16_t *entries = reinterpret_cast<const std::uint16_t *>(table + lists.table);
    // bit 0 (the texture code) as the batch has it: a version without it draws the untextured shapes of a textured batch 1 or 2 off in a
    // few samples (the shader compiler arranges their sums otherwise; 22/12, Zanarkand's descent: 84 samples with it free, 0 kept)
    const std::uint32_t extra = 32u | variants_keep() | (variant & 1u), drop = variants_drop();
    const std::size_t prims = g_prim_keys.size();
    g_tile_keys.resize(lists.tiles);
    std::vector<std::pair<std::uint16_t, std::uint32_t>> counts;   // key, tiles
    for (std::uint32_t i = 0; i < lists.tiles; ++i) {
        std::uint32_t k = 0;
        for (std::uint32_t e = table[i * 2 + 1], end = table[i * 2 + 3]; e < end; ++e) {
            const std::uint16_t index = entries[e];
            if (index >= prims) return false;   // (never)
            k |= g_prim_keys[index];
        }
        const std::uint16_t key = static_cast<std::uint16_t>((k | extra) & ~drop);
        g_tile_keys[i] = key;
        auto it = std::find_if(counts.begin(), counts.end(), [key](const auto &c) { return c.first == key; });
        if (it == counts.end()) counts.emplace_back(key, 1u);
        else ++it->second;
    }
    if (counts.size() < 2) return false;
    std::sort(counts.begin(), counts.end(), [](const auto &a, const auto &b) { return a.second > b.second || (a.second == b.second && a.first < b.first); });
    const std::size_t own = std::min(counts.size(), kMaxGroups) - (counts.size() > kMaxGroups ? 1 : 0);
    g_groups.resize(std::min(counts.size(), kMaxGroups));
    std::uint16_t rest = 0;
    for (std::size_t g = 0; g < counts.size(); ++g) {
        if (g < own) g_groups[g].key = counts[g].first;
        else rest = static_cast<std::uint16_t>(rest | counts[g].first);
    }
    if (own < g_groups.size()) g_groups[own].key = rest;
    for (std::uint32_t i = 0; i < lists.tiles; ++i) {
        std::size_t g = 0;
        while (g < own && g_groups[g].key != g_tile_keys[i]) ++g;
        if (g >= g_groups.size()) g = g_groups.size() - 1;
        g_groups[g].tiles.push_back(i);
    }
    for (TileGroup &g : g_groups) g.count = static_cast<std::uint32_t>(g.tiles.size());
    return true;
}

void plan_decodes(std::uint32_t prims) {
    Batch &b = g_batch;
    g_decodes.clear();
    g_assigned.clear();
    g_setup_taps.clear();
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    const auto ensure_setup_taps = [&] {
        if (g_setup_taps.empty()) {
            g_setup_taps.assign(setups, 0.0);
            for (std::uint32_t q = 0; q < prims; ++q) {
                const std::uint32_t *rec = b.prims.data() + q * kPrimWords;
                if (rec[0] < setups)
                    g_setup_taps[rec[0]] += static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1) * static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
            }
        }
    };
    if (g_tex_dump_enabled || g_tex_overrides_enabled) {
        for (std::uint32_t i = 0; i < setups; ++i) {
            std::uint32_t *w = b.setups.data() + i * kSetupWords;
            if (!(w[0] & 2u)) continue;
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const std::uint32_t bw = 1u << tw, bh = 1u << th;
            // Large dynamic text/glyph pages (such as Silent Hill 2's 512x512 message pages) are drawn with only a few pixels per setup:
            // skip them for both dumping and overriding so text pages are not snapshotted or frozen when loading a dumped folder back.
            bool skip_sparse_page = false;
            if (bw * bh >= 262144u) {
                ensure_setup_taps();
                const double taps = g_setup_taps[i] * ((w[0] & 16384u) ? 4.0 : 1.0);
                if (taps * 8.0 < static_cast<double>(bw * bh)) skip_sparse_page = true;
            }
            if (!skip_sparse_page) {
                if (g_tex_dump_enabled) dump_drawn_texture(w, bw, bh);
                if (g_tex_overrides_enabled) {
                    const std::uint32_t ov = g_pcsx_mode ? resolve_pcsx_override(w, bw, bh) : resolve_tex_override(w, bw, bh);
                    if (ov != 0xFFFFFFFFu) w[24] = ov;
                }
            }
        }
    }
    if (!g_decode) return;
    const bool many = prims > kDecodePrims, cache = g_dec_on && !hw::enabled();
    // A batch of a few shapes that read a texture many times over decodes it as a big batch does (kWideTaps): Final Fantasy X's field
    // backgrounds are layers of two triangles of 512 x 448 with a 512 x 512 palette texture, read in place 3.7 ms a layer on an AMD chip
    // inside a Ryzen at 2x (three layers a picture in places, 23/12); decoded once and kept, they read one word a tap.
    const auto wide = [&](std::uint32_t i) {
        if (many) return true;
        const std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u)) return false;
        ensure_setup_taps();
        return g_setup_taps[i] * ((w[0] & 16384u) ? 4.0 : 1.0) * g_scale * g_scale >= kWideTaps;
    };
    bool any_wide = many;
    for (std::uint32_t i = 0; i < setups && !any_wide; ++i) any_wide = wide(i);
    if (!any_wide && !(cache && g_dec_small)) return;  // a small batch decodes nothing, but may read what is kept
    ++g_dec_batch;
    static const int kKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
    for (std::uint32_t i = 0; i < setups; ++i) {
        std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u) || w[24] != 0xFFFFFFFFu) continue;
        const bool big = wide(i);
        const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
        const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
        // every set-up checks its own clamp or repeat region against the texture, also one that would share a decode (it reads past it otherwise)
        if (!inside(mu, w[18], tw) || !inside(mv, w[19], th)) continue;
        bool shared = false;
        for (const Decode &d : g_assigned) {
            const std::uint32_t *o = b.setups.data() + d.setup * kSetupWords;
            bool same = (o[0] & 32768u) == (w[0] & 32768u);
            for (int k : kKey) same = same && o[k] == w[k];
            if (same) {
                w[24] = d.offset;
                shared = true;
                break;
            }
        }
        if (shared) continue;
        const std::uint32_t words = 1u << (tw + th);
        // Decoding costs the chip about one read per texel of the whole texture, reading in place about one per tap of the pixels that use it.
        // A texture whose shapes cover few pixels is read in place, as a small batch's are (the same texels either way): Silent Hill 2 draws
        // its 512 x 512 palette pages with a few pixels per set-up and many palettes, and decoded 6 to 8 million texels a frame for that.
        // The pixels are the shapes' boxes (more than they cover), four taps each when filtered, and decoding wins from an eighth of the texels on.
        const auto worth = [&] {
            ensure_setup_taps();
            const double taps = g_setup_taps[i] * ((w[0] & 16384u) ? 4.0 : 1.0) * g_scale * g_scale;
            return taps * 8.0 >= static_cast<double>(words);
        };
        if (cache && tw <= 10 && th <= 10) {
            std::uint64_t ident;
            if (texture_id(w, ident) && !(g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1)))) {
                ++g_dec_count.asked;
                std::uint32_t key[8];
                key_of(w, key);
                const std::uint64_t pal = palette_id(w);
                const auto [first, last] = g_kept_index.equal_range(kept_hash(key, pal, ident));
                Kept *found = nullptr;
                for (auto it = first; it != last && !found; ++it) {
                    Kept &e = g_kept[it->second];
                    if (e.pal == pal && e.ident == ident && std::equal(key, key + 8, e.key)) found = &e;
                }
                if (found) {
                    ++g_dec_count.found;
                    found->used = g_serial;
                    found->batch = g_dec_batch;
                    w[24] = found->offset;
                    g_assigned.push_back({i, found->offset, words});
                    continue;
                }
                if (!big) continue;
                if (!worth()) {
                    ++g_dec_count.in_place;
                    continue;
                }
                std::uint32_t offset;
                if (kept_room(tw + th, offset)) {
                    std::uint32_t at;
                    if (!g_kept_free.empty()) {
                        at = g_kept_free.back();
                        g_kept_free.pop_back();
                    } else {
                        at = static_cast<std::uint32_t>(g_kept.size());
                        g_kept.emplace_back();
                    }
                    Kept &e = g_kept[at];
                    std::copy(key, key + 8, e.key);
                    e.pal = pal, e.ident = ident, e.used = g_serial, e.batch = g_dec_batch, e.offset = offset, e.order = tw + th, e.live = true;
                    g_kept_index.emplace(kept_hash(key, pal, ident), at);
                    ++g_dec_count.decoded;
                    g_dec_count.decoded_words += words;
                    w[24] = offset;
                    g_decodes.push_back({i, offset, words});
                    g_assigned.push_back({i, offset, words});
                    continue;
                }
                ++g_dec_count.refused;
            }
        }
        if (!big) continue;
        // a picture (or no room): decoded for this submit only, after the kept part
        if (!worth()) {
            ++g_dec_count.in_place;
            continue;
        }
        if (g_decoded_used + words > kDecodedWords) continue;
        if (g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1))) continue;
        ++g_dec_count.pictures;
        g_dec_count.picture_words += words;
        w[24] = kCachedWords + g_decoded_used;
        g_decodes.push_back({i, w[24], words});
        g_assigned.push_back({i, w[24], words});
        g_decoded_used += words;
    }
}

// Copies the words of graphics memory that the batch's textures read and its pixels write, so that the textures read them as they were before the batch.
// When every such texture lies over the frame in the same page layout (same base, width and page size, the way a draw that reads the picture it is
// drawing over does), only the rectangle of pages those textures cover is copied, row by row (`run` words of every `stride`); else the one range
// from the first to the last word that both touch (follows upstream 883d903).
std::uint32_t mip_top_of(const std::uint32_t *mip);
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top);

std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi, std::uint32_t &stride, std::uint32_t &run) {
    Batch &b = g_batch;
    lo = hi = stride = run = 0;
    if (g_batch_reads.empty()) return 0;
    const Range fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    const auto written = [&](const Range &t) { return t.overlaps(fb.lo, fb.hi) || (b.zwrite && t.overlaps(z.lo, z.hi)); };
    bool any = false;
    for (const Range &t : g_batch_reads) any = any || written(t);
    if (!any) return 0;
    std::uint32_t pw, ph;
    page_size(b.fpsm, pw, ph);
    const int per_row = static_cast<int>(std::max<std::uint32_t>(1, b.fbw * 64 / pw));
    const int fx0 = std::max(b.minx, 0) / static_cast<int>(pw), fy0 = std::max(b.miny, 0) / static_cast<int>(ph);
    const int fx1 = std::max(b.maxx, 0) / static_cast<int>(pw), fy1 = std::max(b.maxy, 0) / static_cast<int>(ph);
    int px0 = 1 << 30, py0 = 1 << 30, px1 = -1, py1 = -1;
    bool rect = fx1 < per_row;
    Range shared;
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t *setup = b.setups.data() + rec[0] * kSetupWords;
        const std::uint32_t *mip = b.any_mip && (rec[0] + 1) * kMipWords <= b.mips.size() ? b.mips.data() + rec[0] * kMipWords : nullptr;
        const std::uint32_t top = mip ? mip_top_of(mip) : 0u;
        if (!(setup[0] & 2u) || (!top && reads_own_word(rec, setup))) continue;
        int u0, v0, u1, v1;
        if (top) {  // a shape that reads mip levels: the whole of every level it can reach (mip_range), never a rectangle of pages
            u0 = v0 = 0;
            u1 = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1) - 1;
            v1 = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1) - 1;
        } else {
            read_rect(rec, setup, u0, v0, u1, v1);
        }
        const Range rectangle = region(setup[12], setup[13], setup[14], u0, v0, u1, v1);  // the whole texture when read_rect cannot say
        const bool repeat = (rec[1] & kKindMask) == 1 && region_repeat(setup);
        const bool listed = repeat && g_exact.state == 1 && g_exact.reads_ok;  // the word sets know what such sprites read (exact_reads)
        Range t = top ? rectangle : listed ? g_exact.reads : repeat ? repeat_range(rec, setup, rectangle) : rectangle;
        if (top) {
            const Range levels = mip_range(setup, mip, top);
            t.add(levels.lo, levels.hi);
        }
        if (b.zwrite && t.overlaps(z.lo, z.hi)) {
            shared.add(std::max(t.lo, z.lo), std::min(t.hi, z.hi));
            rect = false;
        }
        if (!t.overlaps(fb.lo, fb.hi)) continue;
        shared.add(std::max(t.lo, fb.lo), std::min(t.hi, fb.hi));
        std::uint32_t tpw, tph;
        page_size(setup[14], tpw, tph);
        if (top || setup[12] != b.fbp || setup[13] != b.fbw || tpw != pw || tph != ph || repeat || u1 / static_cast<int>(pw) >= per_row) {
            rect = false;
            continue;
        }
        const int x0 = std::max(u0 / static_cast<int>(pw), fx0), y0 = std::max(v0 / static_cast<int>(ph), fy0);
        const int x1 = std::min(u1 / static_cast<int>(pw), fx1), y1 = std::min(v1 / static_cast<int>(ph), fy1);
        if (x0 > x1 || y0 > y1) continue;
        px0 = std::min(px0, x0);
        py0 = std::min(py0, y0);
        px1 = std::max(px1, x1);
        py1 = std::max(py1, y1);
    }
    if (shared.lo >= shared.hi) return 0;
    if (rect && px1 >= 0) {
        const std::uint64_t base = static_cast<std::uint64_t>(b.fbp) * 256 + (static_cast<std::uint64_t>(px0) + static_cast<std::uint64_t>(py0) * per_row) * 8192;
        if (base + static_cast<std::uint64_t>(py1 - py0 + 1) * per_row * 8192 <= kMemorySize) {
            lo = static_cast<std::uint32_t>(base / 4);
            run = static_cast<std::uint32_t>(px1 - px0 + 1) * 2048u;
            stride = static_cast<std::uint32_t>(per_row) * 2048u;
            const std::uint32_t rows = static_cast<std::uint32_t>(py1 - py0 + 1);
            hi = lo + (rows - 1) * stride + run;
            const std::uint32_t words = rows * run * g_scale * g_scale;
            dispatch_linear(kSnapshot, words, push_params({lo, words, stride, run}));
            return words;
        }
    }
    lo = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.lo, kMemorySize) / 4);
    hi = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.hi, kMemorySize) / 4);
    if (hi <= lo) return 0;
    stride = run = hi - lo;
    const std::uint32_t words = (hi - lo) * g_scale * g_scale;
    dispatch_linear(kSnapshot, words, push_params({lo, words, stride, run}));
    return words;
}

void note_raster(std::uint32_t prims, std::uint32_t tiles, std::uint32_t entries, std::uint32_t snapshot) {
    if (g_bench.capturing) {
        const Batch &b = g_batch;
        BenchInfo info;
        info.index = g_commands.size();
        info.prims = prims;
        info.tiles = tiles;
        info.entries = entries;
        info.snapshot = snapshot;
        info.setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
        info.fpsm = b.setups[3];
        info.tpsm = b.setups[14];
        for (std::uint32_t i = 0; i < prims; ++i) {
            const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            const std::uint32_t flags = b.setups[rec[0] * kSetupWords];
            ++info.kinds[rec[1] & 3u];
            const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
            info.bbox += bw * bh;
            info.area += (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
            info.textured += (flags & 2u) ? 1u : 0u;
            info.blended += (flags & 8u) ? 1u : 0u;
            info.ztest += (flags & 512u) ? 1u : 0u;
            info.zwrite += ((flags & 512u) && !(flags & 32u)) ? 1u : 0u;
            info.atest += (flags & 64u) ? 1u : 0u;
            info.bilinear += ((flags & 2u) && (flags & 16384u)) ? 1u : 0u;
            info.fog += (flags & 4u) ? 1u : 0u;
            info.date += (flags & 128u) ? 1u : 0u;
        }
        g_bench_info.push_back(info);
    }
    if (!g_profile_out) return;
    const Batch &b = g_batch;
    const std::uint32_t *first = b.setups.data();
    std::uint32_t textured = 0;
    for (std::uint32_t i = 0; i < prims; ++i) textured += (b.setups[b.prims[i * kPrimWords] * kSetupWords] & 2u) ? 1u : 0u;
    g_command_info.push_back({g_commands.size(), {prims, tiles, entries, snapshot, b.prims[1], first[3] | (first[14] << 8) | (first[6] << 16), first[0], textured}});
}

// The open batch's lists, started on the tile helper while the batch is still being drawn (tiles.hpp, kStreamStep); nullptr when there is none.
tiles::Job *g_stream = nullptr;

// The open batch's records are dropped, or move at a submit: its started lists are given up (flush_batch then builds them another way).
void drop_stream() {
    if (!g_stream) return;
    tiles::cancel(g_stream);
    g_stream = nullptr;
}

void reset_batch() {
    drop_stream();
    Batch &b = g_batch;
    exact_reset();
    b.prims.clear();
    b.setups.clear();
    b.mips.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    g_batch_reads.clear();
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

// Workgroups of the raster program for a batch's lists: one per tile, or one per strip (PS2_GPU_STRIPS, STRIPS in gs.wgsl).
std::uint32_t raster_groups(const tiles::Lists &lists) {
    return lists.strips ? lists.tiles * static_cast<std::uint32_t>(tiles::strips()) : g_split ? lists.tiles * (g_tile / 2) : lists.tiles;
}

// Puts the lists of a job the helper has finished into the arena and fills in the parameter record and the command that flush_batch left open for them.
void place_tiles(tiles::Job *job) {
    const tiles::Lists &lists = job->result;
    if (job->param >= g_param_records.size() || job->command >= g_commands.size()) {  // cannot happen; a started job always has its slots before it is finished
        std::fprintf(stderr, "[tiles] BAD job: parameter record %u of %zu, command %u of %zu\n", job->param, g_param_records.size(), job->command, g_commands.size());
        std::abort();
    }
    const std::uint32_t tile_offset = static_cast<std::uint32_t>(g_arena.size());
    std::memcpy(g_arena.grow(lists.words), job->lists.data(), static_cast<std::size_t>(lists.words) * 4);
    if (tiles::logging()) tiles::note_lists(job->lists.data(), lists);
    std::array<std::uint32_t, kParamStride / 4> &record = g_param_records[job->param];
    record[0] = tile_offset;
    record[3] = lists.tiles;
    record[4] = tile_offset + lists.table;
    Command &c = g_commands[job->command];
    const std::uint32_t groups = raster_groups(lists);
    c.x = std::min(groups, 1024u);
    c.y = (groups + 1023) / 1024;
    c.strips = lists.strips || g_split;
    tiles::release(job);
}

// Places the finished jobs, oldest first; with `all` it waits for the jobs that are not done yet.
void finish_tiles(bool all) {
    if (all) drop_stream();  // a submit while a batch is open: its records move to the front of the array (Shapes::restart)
    if (all) tiles::build_waiting();  // the jobs the helper has not reached: built here rather than waited for
    while (tiles::Job *job = tiles::next_finished(all)) place_tiles(job);
}

// The tile helper may build the lists (tiles.hpp); see flush_batch.
bool tiles_to_helper() { return tiles::threaded() && !g_live && !g_bench.capturing && !g_profile_out && !hw::enabled(); }

void flush_batch() {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    if (g_live) {  // the card takes the batch, or the painter does and the card's pictures are told what it reads and writes
        static_assert(sizeof(Range) == 16, "the card path reads the texture ranges as pairs of 64-bit numbers");
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        const hw::LiveBatch lb{b.prims.data(), prims, b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), b.fbp, b.fbw, b.fpsm, b.zbp, b.zpsm, b.zte, b.zwrite,
                               b.minx, b.miny, b.maxx, b.maxy, reinterpret_cast<const std::uint64_t *>(g_batch_reads.data()), static_cast<std::uint32_t>(g_batch_reads.size()), frame_count()};
        hw::pal_write(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);  // the palette record sees what this batch overwrites
        if (b.zwrite) hw::pal_write(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
        if (b.route == 1 && hw::live_batch(lb)) {
            reset_batch();
            return;
        }
        hw::live_painter(lb);
    }
    // The tile lists (tiles.cpp): which tiles every shape touches, and the table and lists the raster program reads. On a threaded run the helper builds them
    // while this thread goes on with the batch, and finish_tiles fills in what they are for (the numbers in the parameter record and the command) when they are
    // done; else they are built here, as they always were. The card path and the replay capture (PS2_GPU_BENCH) want the numbers at once, so they build here.
    finish_tiles(false);
    // A big batch whose lists the helper started while it was drawn (draw, kStreamStep): it gets the last records now (unless the lists are now wanted at once).
    if (g_stream && !tiles_to_helper()) drop_stream();
    tiles::Job *const streamed = g_stream;
    if (streamed) tiles::close(streamed, b.prims.data(), prims);
    g_stream = nullptr;
    // With kMaxBacklog jobs waiting the helper is behind (mostly on one big batch while many small ones follow): this batch's lists are then built here
    // at once instead of waiting for the oldest job, so neither thread waits for the other. A batch of a few shapes is built here too: handing it
    // over (and waking the helper) costs more than building it (the God of War ship fight ends about 100 batches a frame after one shape).
    tiles::Job *const job = streamed ? streamed
                            : tiles_to_helper() && prims >= tiles::kMinJob && tiles::backlog() < tiles::kMaxBacklog ? tiles::start(b.prims.data(), prims) : nullptr;
    plan_decodes(prims);
    const std::uint16_t variant = raster_variant(prims);   // (after plan_decodes: it gives setups their decoded textures)
    const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);  // the records stay where draw() wrote them (g_shapes, kept by commit() below); place_shapes adds the arena's size at submit
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    // The mipmap table only when a setup of the batch has one (the draw program then reads it for every setup; prm 9 is ~0 otherwise)
    const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
    for (const Decode &d : g_decodes) dispatch_linear(kDecode, d.words, push_params({setup_offset + d.setup * kSetupWords, d.offset, d.words}));
    std::uint32_t tile_offset = 0;
    tiles::Lists lists;
    if (!job) {
        tile_offset = static_cast<std::uint32_t>(g_arena.size());
        lists = tiles::build_now(b.prims.data(), prims, [](void *, std::size_t words) { return g_arena.grow(words); }, nullptr);
        if (tiles::logging()) tiles::note_lists(g_arena.data() + tile_offset, lists);
    }
    const std::uint32_t list_offset = tile_offset + lists.table;
    std::uint32_t snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run;
    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run);
    const std::uint32_t param = push_params({tile_offset, prim_offset, setup_offset, lists.tiles, list_offset, snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run, mip_offset});
    note_raster(prims, lists.tiles, lists.total, snapshot);
    if (stat::g_on) {
        stat::batch(prims, kWhyName[g_why]);
        if (!g_batch_log) g_why = kWhyFlush;
    }
    if (g_batch_log) {
        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) std::fprintf(stderr, "[break] %s %u\n", kWhyName[g_why], prims);
        ++g_why_runs[g_why];
        g_why_prims[g_why] += prims;
        g_why = kWhyFlush;
    }
    if (g_bench.capturing && hw::enabled()) hw::capture_batch(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(g_commands.size()), b.prims.data(), prims, b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords));
    const std::uint32_t groups = raster_groups(lists);
    if (!job && !lists.strips && !g_split && !g_prim_keys_same && lists.tiles >= kGroupMinTiles && variants_on() && tile_groups_on() &&
        group_tiles(tile_offset, lists, variant)) {
        // one command per group of tiles (group_tiles): the batch's record, with the group's tiles (prm 3) listed at prm 10
        for (std::size_t g = 0; g < g_groups.size(); ++g) {
            const TileGroup &tg = g_groups[g];
            const std::uint32_t index_offset = arena_append(tg.tiles.data(), tg.tiles.size() * 4);
            const std::uint32_t gp = g ? push_params({tile_offset, prim_offset, setup_offset, tg.count, list_offset, snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run,
                                                      mip_offset, index_offset})
                                       : param;
            if (!g) {
                g_param_records[param][3] = tg.count;
                g_param_records[param][10] = index_offset;
            }
            if (g && g_bench.capturing && !g_bench_info.empty() && g_bench_info.back().index + 1 == g_commands.size()) {
                BenchInfo more = g_bench_info.back();   // (the bench's line for each group: the batch's numbers, the group's tiles)
                more.index = g_commands.size();
                g_bench_info.push_back(more);
            }
            if (g_bench.capturing && !g_bench_info.empty() && g_bench_info.back().index == g_commands.size()) g_bench_info.back().tiles = tg.count;
            // PS2_GPU_TILE_GROUPS_SAMEKEY=1 (tests): every group runs the batch's own version, so only the split into commands differs
            static const bool same_key = [] { const char *v = std::getenv("PS2_GPU_TILE_GROUPS_SAMEKEY"); return v && std::string(v) == "1"; }();
            g_commands.push_back({kRaster, std::min(tg.count, 1024u), (tg.count + 1023) / 1024, gp, mip_offset != 0xFFFFFFFFu, false, same_key ? variant : tg.key});
            g_shape_params.push_back(gp);
        }
    } else {
        g_commands.push_back({kRaster, std::min(groups, 1024u), (groups + 1023) / 1024, param, mip_offset != 0xFFFFFFFFu, lists.strips || g_split, variant});
        g_shape_params.push_back(param);
    }
    if (job) {  // the helper has the records; the slots wait for its numbers
        job->param = param;
        job->command = static_cast<std::uint32_t>(g_commands.size() - 1);
    }
    mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy));
    mark_high(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), b.fpsm);
    if (b.zwrite) {
        mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
        mark_high(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), b.zpsm);
    }
    if (g_dec_on) {  // the decode cache: this batch's decodes saw memory as it was, its draws are writers
        stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true);
        if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true);
    }
    if (hwcache::g_on) {  // the texture cache (hwcache.hpp): this batch reads its textures as they are now, then its draws are writers
        if (hwcache::counting()) hwcache::batch_textures(b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), kSetupWords);
        hwcache::write_region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
        if (b.zwrite) hwcache::write_region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
    }
    if (g_bench.capturing && hw::enabled() && hw::match())  // PS2_GPU_HW_MATCH=1: neutralise the shapes the trial does not draw, so both pictures lack them (after
        for (std::uint32_t i = 0; i < prims; ++i) {           // everything above has read the records as they were)
            std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            if (!hw::left_out(rec, b.setups.data() + rec[0] * kSetupWords)) continue;
            rec[2] = 0x7FFF7FFFu;
            rec[3] = 0;
        }
    b.prims.commit();
    reset_batch();
}

[[gnu::noinline]] void batch_ranges_now() {
    Batch &b = g_batch;
    b.rx0 = b.minx;
    b.ry0 = b.miny;
    b.rx1 = b.maxx;
    b.ry1 = b.maxy;
    b.fb_range = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    b.z_range = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
}

// The ranges are made again only when the batch's box grew; the check is inlined, as draw() asks for every textured shape.
[[gnu::always_inline]] inline void batch_ranges() {
    const Batch &b = g_batch;
    if (b.rx0 == b.minx && b.ry0 == b.miny && b.rx1 == b.maxx && b.ry1 == b.maxy) return;
    batch_ranges_now();
}

bool batch_conflict(const Range &r, bool clut) {
    Batch &b = g_batch;
    if (b.prims.empty()) return false;
    batch_ranges();
    if (b.fb_range.overlaps(r.lo, r.hi)) return true;
    if (b.zte && b.z_range.overlaps(r.lo, r.hi)) return true;
    if (!clut)
        for (const Range &t : g_batch_reads)
            if (t.overlaps(r.lo, r.hi)) return true;
    return false;
}

// Uploads in squares (on by default; PS2_GPU_UPLOAD_BLOCKS=0 turns it off): an upload command whose records allow it runs in 8 x 8 squares of the rectangle (upload in gs.wgsl). A record allows it when no two
// of its pixels can land on the same place of graphics memory, so that the order in which they are written cannot matter: its rows stay inside the
// 2048-pixel space without wrapping, it is no wider than its buffer (else a row runs into the next row of pages), and its pages are fewer than the 512
// of the whole memory. The others keep one thread per pixel in arrival order.
bool g_upload_blocks = false;
bool upload_in_squares(const std::uint32_t *q) {
    const std::uint32_t bw = q[1], psm = q[2], sax = q[3], say = q[4], rrw = q[5], done = q[6], pixels = q[7];
    if (!rrw || !pixels || hw::enabled()) return false;
    const std::uint32_t first = done / rrw, last = (done + pixels - 1) / rrw;
    if (sax + rrw > 2048 || say + last > 2047) return false;
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint32_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    if ((sax + rrw - 1) / pw >= per_row) return false;
    const std::uint32_t lo = sax / pw + (say + first) / ph * per_row, hi = (sax + rrw - 1) / pw + (say + last) / ph * per_row;
    return hi - lo < 512;
}

// PS2_UPLOAD_STAT=1 (tests): every 300 frames, how the uploads were grouped into commands and why a group ended (2026-12-20: the
// profile of FFX at 2x showed ~100 upload commands a frame of 256 pixels each, a third to a half of the GPU's time on an RTX 4090)
struct UploadStat {
    std::uint64_t uploads = 0, commands = 0, by_format = 0, by_box = 0, by_clut = 0, at_end = 0, calls = 0, alone = 0, by_draw = 0, frame = 0, skipped = 0;
} g_upload_stat;
std::uint64_t g_uploads_skipped = 0;  // uploads left out since the start: their bytes were in place already (queue_upload)
void upload_stat_tick() {
    static const bool on = os::env("PS2_UPLOAD_STAT") == "1";
    if (!on) return;
    UploadStat &u = g_upload_stat;
    if (!u.frame) u.frame = frame_count();
    if (frame_count() < u.frame + 300) return;
    std::fprintf(stderr, "[upload-stat] %llu frames: %llu uploads in %llu commands; a group ended at another format in the same pages %llu, at an "
                 "overlapping box %llu, at a palette load %llu, at the end of the list %llu; lists %llu (%llu with one upload); uploads that had to wait for the draws before them %llu; "
                 "left out (their bytes in place already) %llu\n",
                 static_cast<unsigned long long>(frame_count() - u.frame), static_cast<unsigned long long>(u.uploads), static_cast<unsigned long long>(u.commands),
                 static_cast<unsigned long long>(u.by_format), static_cast<unsigned long long>(u.by_box), static_cast<unsigned long long>(u.by_clut),
                 static_cast<unsigned long long>(u.at_end), static_cast<unsigned long long>(u.calls), static_cast<unsigned long long>(u.alone), static_cast<unsigned long long>(u.by_draw),
                 static_cast<unsigned long long>(u.skipped));
    u = UploadStat{};
    u.frame = frame_count();
}

void emit_pre() {
    upload_stat_tick();
    if (!g_pre.empty()) {
        ++g_upload_stat.calls;
        std::size_t ups = 0;
        for (const PreOp &o : g_pre) ups += o.clut ? 0 : 1;
        if (ups == 1) ++g_upload_stat.alone;
    }
    std::size_t i = 0;
    while (i < g_pre.size()) {
        const bool clut = g_pre[i].clut;
        std::size_t j = i + 1;
        while (j < g_pre.size() && g_pre[j].clut == clut) {
            bool overlap = false;
            if (!clut)
                for (std::size_t k = i; k < j && !overlap; ++k) {
                    overlap = uploads_overlap(g_pre[k], g_pre[j]);
                    if (overlap) {
                        const PreOp &a2 = g_pre[k], &b2 = g_pre[j];
                        if (a2.rec[0] != b2.rec[0] || a2.rec[1] != b2.rec[1] || a2.rec[2] != b2.rec[2]) ++g_upload_stat.by_format;
                        else ++g_upload_stat.by_box;
                    }
                }
            if (overlap) break;
            ++j;
        }
        if (!clut) {
            g_upload_stat.uploads += j - i;
            ++g_upload_stat.commands;
            if (j >= g_pre.size()) ++g_upload_stat.at_end;
            else if (g_pre[j].clut) ++g_upload_stat.by_clut;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(j - i);
        if (!clut && g_upload_blocks) {  // the uploads in 8 x 8 squares (upload in gs.wgsl, prm(3) = 1), when every record allows it
            bool fits = true;
            for (std::size_t k = i; k < j && fits; ++k) fits = upload_in_squares(g_pre[k].rec);
            if (fits) {
                std::uint32_t *records = g_arena.grow(count * 16u);
                const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
                std::uint32_t squares = 0;
                for (std::size_t k = i; k < j; ++k) {
                    const std::uint32_t *q = g_pre[k].rec;
                    std::uint32_t *r = records + (k - i) * 16;
                    std::memcpy(r, q, 11 * 4);
                    const std::uint32_t first = q[6] / q[5], last = (q[6] + q[7] - 1) / q[5];
                    const std::uint32_t bx0 = q[3] / 8, bx1 = (q[3] + q[5] - 1) / 8, by0 = (q[4] + first) / 8, by1 = (q[4] + last) / 8;
                    r[11] = squares;
                    r[12] = bx0;
                    r[13] = by0;
                    r[14] = bx1 - bx0 + 1;
                    r[15] = 0;
                    squares += (bx1 - bx0 + 1) * (by1 - by0 + 1);
                }
                if (g_live) {
                    hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
                    for (std::size_t k = i; k < j; ++k) hw::live_writer(g_pre[k].range.lo, g_pre[k].range.hi);
                }
                if (squares) g_commands.push_back({kUpload, std::min(squares, 1024u), (squares + 1023) / 1024, push_params({offset, count, squares, 1})});
                i = j;
                continue;
            }
        }
        std::uint32_t *records = g_arena.grow(count * 12u);
        const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
        std::uint32_t total = 0;
        for (std::size_t k = i; k < j; ++k) {
            std::memcpy(records + (k - i) * 12, g_pre[k].rec, sizeof g_pre[k].rec);
            if (!clut) {
                records[(k - i) * 12 + 11] = total;
                total += g_pre[k].rec[7];
            }
        }
        if (g_live) {  // the card's pictures are told at the point of the command stream where the upload (a writer) or the palette load (a reader) runs
            hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
            for (std::size_t k = i; k < j; ++k) clut ? hw::live_reader(g_pre[k].range.lo, g_pre[k].range.hi) : hw::live_writer(g_pre[k].range.lo, g_pre[k].range.hi);
        }
        const std::size_t before = g_commands.size();
        if (clut) g_commands.push_back({kLoadClut, (count + 15) / 16, 1, push_params({offset, count})});  // one workgroup per 16 palette loads (CLUT_CHUNK in gs.wgsl)
        else dispatch_linear(kUpload, total, push_params({offset, count, total}));
        if (g_bench.capturing && hw::enabled() && g_commands.size() > before) {
            Range both;
            for (std::size_t k = i; k < j; ++k) both.add(g_pre[k].range.lo, g_pre[k].range.hi);
            hw::capture_pre(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(before), clut, both.lo, both.hi);
            if (hwcache::g_on) hwcache::capture_pre(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(before), i, j);
        }
        i = j;
    }
    g_pre.clear();
    if (hwcache::g_on) hwcache::pending_clear();
}

void emit_all() {
    emit_pre();
    flush_batch();
}

void queue_pre(const PreOp &op) {
    g_why = op.clut ? kWhyClut : kWhyUpload;
    if (batch_conflict(op.range, op.clut)) {
        if (!op.clut) ++g_upload_stat.by_draw;
        emit_all();
    }
    g_why = kWhyFlush;
    g_pre.push_back(op);
}

void submit(WGPUTextureView present_view);

std::uint64_t queue_upload(const std::uint8_t *bytes, std::size_t size, std::uint32_t lead_bits) {
    Image &im = g_image;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    if (bits <= lead_bits) return 0;
    const std::uint32_t pixels = static_cast<std::uint32_t>(std::min<std::uint64_t>((bits - lead_bits) / im.bpp, im.total - im.done));
    if (!pixels) return 0;
    const std::uint64_t used = lead_bits + static_cast<std::uint64_t>(pixels) * im.bpp;
    PreOp op;
    const auto n = static_cast<std::size_t>((used + 7) / 8);
    std::uint32_t offset = 0, source = 0;
    std::uint64_t upload_key = 0;
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        upload_key = key;
        bool cached = cache_find(key, bytes, n, offset);
        if (!cached && ++g_cache_seen[key] >= 2) {
            cached = cache_insert(key, bytes, n, offset);
            // The ring cannot evict its oldest entry while the pending submit reads it. A texture drawn every frame
            // is read again before the next insert, so without a submit here the cache would take nothing new
            // once it wraps, and every upload from then on goes through the per-submit buffer.
            if (!cached && !g_cache_ring.empty() && g_cache_ring.front().used == g_serial) {
                emit_all();
                submit(nullptr);
                cached = cache_insert(key, bytes, n, offset);
            }
        }
        if (cached) source = 0x80000000u;
        if (g_cache_seen.size() > 65536) g_cache_seen.clear();
    } else if ((g_tex_overrides_enabled || g_tex_dump_enabled) && im.done == 0 && n >= 64) {
        upload_key = content_key(bytes, n);
    }
    if (!source) offset = arena_append(bytes, n);
    const std::uint32_t rec[11] = {im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, offset, lead_bits, im.bpp | source};
    std::memcpy(op.rec, rec, sizeof rec);
    const std::uint32_t first = im.done / im.rrw, last = (im.done + pixels - 1) / im.rrw;
    op.range = region(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1),
                      static_cast<int>(im.dsay + last));
    op.x0 = im.dsax;
    op.x1 = im.dsax + im.rrw - 1;
    op.y0 = im.dsay + first;
    op.y1 = im.dsay + last;
    op.image = im.id;
    const Range pal_range_of_upload = op.range;
    queue_pre(op);
    const bool upload_changed = g_dec_on ? id_upload(op.rec, source ? mix64(g_cache_uid, 0xCAC4Eull) : n < kCacheMinBytes ? bytes_id(bytes, n) : fresh_id()) : true;  // after queue_pre, as hwcache below
    // An upload whose every block holds these bytes already changes nothing in graphics memory (id_upload, the decode cache's identities: each
    // block written whole, last by an upload of the same bytes to the same place, and no draw, copy, loaded state or other upload there since;
    // queue_pre has flushed the open batch if it touches these pages, so its draws are counted): its command is left out (23/12). Everything else
    // (the cut of the batch, the identities, the texture packs' keys) stays as it was. Not with the card path, which follows the uploads itself.
    // PS2_UPLOAD_SKIP=0 sends every upload (an A/B aid).
    static const bool upload_skip = os::env("PS2_UPLOAD_SKIP") != "0";
    if (!upload_changed && upload_skip && g_dec_on && !g_live && !hwcache::g_on && !g_pre.empty() && !g_pre.back().clut) {
        g_pre.pop_back();
        ++g_upload_stat.skipped;
        ++g_uploads_skipped;
    }
    if (g_tex_overrides_enabled || g_tex_dump_enabled) {
        if (op.range.lo < op.range.hi) {
            const std::uint32_t b0 = static_cast<std::uint32_t>(op.range.lo >> 8) & 0x3FFFu;
            const std::uint32_t b1 = static_cast<std::uint32_t>((op.range.hi - 1) >> 8) & 0x3FFFu;
            for (std::uint32_t b = b0; b <= b1; ++b) g_dbp_tex_key[b] = 1ull;
        }
        const bool single_whole = (im.done == 0 && pixels >= im.total && im.dsax == 0 && im.dsay == 0 && im.dpsm != PSMCT32 && im.dpsm != PSMZ32);
        if (single_whole && upload_key != 0 && g_tex_index.find(upload_key) != g_tex_index.end())
            note_tex_upload_key(im.dbp, upload_key);
        if (upload_changed) copy_upload_to_vram_1x(im, bytes, n, pixels, lead_bits);
    }
    if (g_live) hw::pal_upload(im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, static_cast<std::uint32_t>(lead_bits), im.bpp, bytes, size, pal_range_of_upload.lo, pal_range_of_upload.hi);
    if (hwcache::g_on)  // after queue_pre: a batch that reads this memory was flushed by it and saw the old numbers
        hwcache::write_upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1), static_cast<int>(im.dsay + last),
                               lead_bits == 0 && im.done % im.rrw == 0 && (pixels % im.rrw == 0 || im.done + pixels >= im.total), bytes, size);
    im.done += pixels;
    return used;
}

void finish_image_if_done() {
    Image &im = g_image;
    if (im.done < im.total) return;
    im.active = false;
    im.pending.clear();
    paste_watch_end();
    const std::uint32_t psm = im.dpsm;
    // the formats that write whole words (or whole parts of them that a picture is read in) leave no upscaled picture behind
    const bool whole = psm == PSMCT32 || psm == PSMCT16 || psm == PSMCT16S || psm == PSMT8 || psm == PSMT4 || psm == PSMZ32 || psm == PSMZ16 || psm == PSMZ16S;
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    // every page the upload touches, even in part: a texture sheet smaller than a page (Urban Reign's 128 x 64 4-bit button icons, put
    // where the fights draw their glow) must not be read as an upscaled picture (kUpscaledSource)
    const std::uint32_t per_row = std::max<std::uint32_t>(1, im.dbw * 64 / pw), rows = im.rrw ? im.total / im.rrw : 0;
    if (!rows) return;
    for (std::uint32_t py = im.dsay / ph; py <= (im.dsay + rows - 1) / ph; ++py)
        for (std::uint32_t px = im.dsax / pw; px <= (im.dsax + im.rrw - 1) / pw; ++px) {
            const std::uint32_t page = ((im.dbp * 256 + (px + py * per_row) * 8192) >> 13) & 511u;
            g_uploaded[page] = true;
            g_upload_frame[page] = g_seen_frame.load(std::memory_order_relaxed) + 1;
            if (whole && g_rendered[page]) note_marked(page, false);
            if (whole) g_rendered[page] = false;
            upload_high(Range{static_cast<std::uint64_t>(page) * 8192, static_cast<std::uint64_t>(page) * 8192 + 8192}, psm);
        }
}

void flush_image() {
    Image &im = g_image;
    if (!im.active || im.pending.empty()) return;
    const std::uint64_t used = queue_upload(im.pending.data(), im.pending.size(), im.lead_bits);
    if (!used) return;
    im.pending.erase(im.pending.begin(), im.pending.begin() + static_cast<std::ptrdiff_t>(used / 8));
    im.lead_bits = static_cast<std::uint32_t>(used % 8);
    finish_image_if_done();
}

void flush_all() {
    flush_image();
    emit_all();
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    std::fprintf(stderr, "[gpu] error %d: %.*s\n", static_cast<int>(type), static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
}

void pump() {
#ifdef __EMSCRIPTEN__
    browser_yield();
    wgpuInstanceProcessEvents(g_instance);
#else
    if (g_device) wgpuDevicePoll(g_device, true, nullptr);
    else wgpuInstanceProcessEvents(g_instance);
#endif
}

void wait_until(const bool &flag) {
    while (!flag) pump();
}

const bool g_ts_log = os::env("PS2_GPU_TS_LOG") == "1";   // tests: each batch of timestamps in the log
void query_mapped(WGPUMapAsyncStatus status, WGPUStringView, void *batch, void *) {
    const auto b = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(batch));
    g_ts_state[b].store(status == WGPUMapAsyncStatus_Success ? 3 : 0, std::memory_order_release);
    if (g_ts_log && status != WGPUMapAsyncStatus_Success) std::fprintf(stderr, "[gpu-ts] batch %u was not mapped (status %d)\n", b, static_cast<int>(status));
}
void map_batch(std::uint32_t b) {   // after the submit that wrote its last slot (that thread's)
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = query_mapped;
    cb.userdata1 = reinterpret_cast<void *>(static_cast<std::uintptr_t>(b));
    wgpuBufferMapAsync(g_query_read[b], WGPUMapMode_Read, 0, kTsBatch * 32, cb);
}
// The batches that came back: their times added up
void read_batches() {
    for (std::uint32_t b = 0; b < kTsBatches; ++b) {
        if (g_ts_state[b].load(std::memory_order_acquire) != 3) continue;
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_query_read[b], 0, kTsBatch * 32));
        std::uint64_t sum = 0, n = 0;
        for (std::uint32_t i = 0; t && i < g_ts_fill[b]; ++i) {
            const std::uint64_t *q = t + i * 4;
            std::uint64_t ticks = 0;
            if (q[1] > q[0]) ticks += q[1] - q[0];
            if (q[3] > q[2]) ticks += q[3] - q[2];
            if (q[1] > q[0]) {
                sum += static_cast<std::uint64_t>(static_cast<double>(ticks) * g_ts_ns_per_tick);
                ++n;
            }
        }
        if (g_ts_log) {
            static int told = 0;
            if (told++ < 40) std::fprintf(stderr, "[gpu-ts] frame %llu: batch %u, %llu of %u submits timed, %.3f ms\n", static_cast<unsigned long long>(frame_count()), b,
                                          static_cast<unsigned long long>(n), g_ts_fill[b], sum / 1e6);
        }
        g_measured_ns += sum;
        g_measured += n;
        wgpuBufferUnmap(g_query_read[b]);
        g_ts_fill[b] = 0;
        g_ts_state[b].store(0, std::memory_order_release);
    }
    // the submits not timed at the average of those that were
    if (g_measured) g_busy_est_ns = static_cast<std::uint64_t>(static_cast<double>(g_measured_ns) * static_cast<double>(g_total_passes) / static_cast<double>(g_measured));
}

// Even presents (framework.md 4.3): each picture leaves at the game's own refresh, one every 1/50 or 1/59.94 s, on a steady grid. The
// emulation hands pictures over at uneven times (it keeps pace with the sound), and a Mailbox or Immediate surface shows them as they
// come: a 25 fps picture stayed 36 ms on the screen, the next 44 ms (RTSS drew a thick frametime line). PS2_PRESENT_PACE=0 turns it off.
// Every 1000 pictures the log gives the gaps between presents (PS2_PRESENT_PACE_LOG=0: not).
// The gaps between presents, as the screen gets them (the FPS box's line: host/window.cpp reads them with present_gap; measured where the
// picture leaves, like RTSS, not where the window thread renders it, which is uneven by design and drew a thick line).
std::atomic<std::uint64_t> g_present_gaps_seen{0};
float g_present_gaps[256] = {};
std::atomic<bool> g_fast{false};  // set_fast (below, outside this file's own names)
// The emulation thread at each vblank (host window.cpp, note_emulation_wait): the vblanks, and those at which it waited for this thread
// to take its picture (post_present). Many of them: this thread is the slow one, and the presents' room (below) is what holds it.
std::atomic<std::uint32_t> g_emu_vblanks{0}, g_emu_waits{0};

// PS2_PRESENT_GAPS=<file> (tests): one line per present: ms since start when the picture came, when it left the pacing, how long
// wgpuSurfacePresent took, and the game's frame
std::FILE *gaps_file() {
    static std::FILE *f = [] { const std::string p = os::env("PS2_PRESENT_GAPS"); return p.empty() ? nullptr : std::fopen(p.c_str(), "w"); }();
    return f;
}
double g_gap_came = 0, g_gap_left = 0;
double ms_since_start() {
    using C = std::chrono::steady_clock;
    static const C::time_point t0 = C::now();
    return std::chrono::duration<double, std::milli>(C::now() - t0).count();
}
void pace_present_inner();
void pace_present() {
    if (!gaps_file()) { pace_present_inner(); return; }
    g_gap_came = ms_since_start();
    pace_present_inner();
    g_gap_left = ms_since_start();
}
void surface_present() {
    std::FILE *f = gaps_file();
    const double t = f ? ms_since_start() : 0;
    wgpuSurfacePresent(g_surface);
    if (f) std::fprintf(f, "%.3f %.3f %.3f %llu %d\n", g_gap_came, g_gap_left, ms_since_start() - t, static_cast<unsigned long long>(g_seen_frame.load(std::memory_order_relaxed)), g_fast.load(std::memory_order_relaxed) ? 1 : 0);
}
void pace_present_inner() {
    using C = std::chrono::steady_clock;
    static const bool pace_on = os::env("PS2_PRESENT_PACE") != "0";
    const bool on = pace_on && !g_fast.load(std::memory_order_relaxed);
    static const bool tell = os::env("PS2_PRESENT_PACE_LOG") != "0";
    static C::time_point next{}, last{};
    static double sum = 0, sum2 = 0, worst = 0;
    static unsigned count = 0, off = 0;
    const double hz = ps2::refresh_rate() > 55 ? 59.94 : 50.0;
    const auto period = std::chrono::duration_cast<C::duration>(std::chrono::duration<double>(1.0 / hz));
    // PS2_PRESENT_TEST_BUSY=<ms> (tests): this thread takes that much longer for each picture, like a slower PC (Proton: Tiago, 20/12)
    static const double test_busy = std::clamp(std::atof(os::env("PS2_PRESENT_TEST_BUSY").c_str()), 0.0, 30.0);
    if (test_busy > 0) {
        const C::time_point until = C::now() + std::chrono::duration_cast<C::duration>(std::chrono::duration<double, std::milli>(test_busy));
        while (C::now() < until) {
        }
    }
    C::time_point now = C::now();
    if (on) {
        // The grid follows the pictures (2026-12-19, FFX 1.0.9: the RTSS line was still thick, 40-50% of the gaps more than 2 ms off).
        // Measured on the user's PC (PS2_PRESENT_GAPS): the pictures come with a spread of 6 ms and a little slower than 50 a second
        // on average, so a fixed grid with no room was late for half of them (each one left as it came: 15 then 25 ms) and started
        // over whenever it ran ahead. Now the grid stays `slack` behind the pictures (PS2_PRESENT_SLACK ms, default 16): a picture
        // that comes up to that late still leaves on the grid, and the grid's phase is pulled slowly (a twentieth of the error, at most
        // 0.5 ms a picture) towards "slack behind the pictures", and its step follows the pictures' rate (below). Far off (a stall,
        // a load, a pause): a new grid. A phase pull alone (0.3 ms) did not follow the game after 4x (49.2 a second: 34 of 600 gaps
        // off), nor a stronger one (1 ms) a game at 48.9 (5% off): the grid lost its room. The room (Tiago's save, 2000 presents at
        // 1x): 12 ms, 18 gaps more than 2 ms off (new pictures that took long to draw came up to 10 ms late); 16 ms, 6; 20 ms, none, but
        // the game itself slowed to 47.7 a second (the wait holds the thread that draws the next picture), so 16.
        static const double slack_max = [] {
            const std::string v = os::env("PS2_PRESENT_SLACK");
            return v.empty() ? 16.0 : std::clamp(std::atof(v.c_str()), 0.0, 30.0);
        }();
        // the pictures' own rate (a slow average of the gaps between them, within 5% of the console's): the grid's step, so a game the
        // sound steers a little slower or faster (after 4x: 49.2 a second for a while; 48.9 measured with some sound devices) keeps
        // its room instead of losing it a little every picture
        static C::time_point came{};
        static double step_ms = 0;
        const double nominal_ms = 1000.0 / hz;
        if (step_ms == 0) step_ms = nominal_ms;
        // The room shrinks when it costs speed (2026-12-20, FFX 1.0.9 under Proton, Tiago: a steady 47.8 a second, 20.9 ms a picture).
        // This thread waits for the room and then draws the next picture: when drawing takes longer than the picture's 20 ms minus
        // the room (more than 4 ms), the next picture comes later, the grid's phase and step follow it, and the game, which waits at
        // its vblank for this thread, slows to the step's limit (5%). Waiting for this thread alone is no sign: with the room the game
        // waits at almost every vblank on a fast PC too, and that keeps it at 50.0 a second (it then waits less for the sound). Each
        // second: if the game ran more than 1.2% slower than the console and waited for this thread at more than a quarter of its
        // vblanks, the room loses 4 ms and may not grow back past 2 ms under where that happened; 5 seconds at full speed give 1 ms
        // back, 120 raise that ceiling by 1 ms (a lighter scene). Measured with PS2_PRESENT_TEST_BUSY=9 (RTX 4090, Zanarkand, 3x):
        // a fixed room 47.0 a second, this one 16 -> 8 ms in 2 s and then 49.7, the same as without the busy time (the dummy sound's
        // own rate); without it the room stays 16. PS2_PRESENT_ROOM_ADAPT=0 (tests): the room stays.
        static const bool adapt = os::env("PS2_PRESENT_ROOM_ADAPT") != "0";
        static double slack_ms = slack_max, ceiling = slack_max;
        static C::time_point checked{};
        static unsigned calm = 0;
        if (checked == C::time_point{} || now - checked > std::chrono::seconds(3)) {  // the first picture, or after a pause: count anew
            checked = now;
            g_emu_vblanks.store(0, std::memory_order_relaxed);
            g_emu_waits.store(0, std::memory_order_relaxed);
        } else if (now - checked >= std::chrono::seconds(1)) {
            const C::time_point checked_was = checked;
            checked = now;
            const std::uint32_t v = g_emu_vblanks.exchange(0, std::memory_order_relaxed), w = g_emu_waits.exchange(0, std::memory_order_relaxed);
            if (adapt && v >= 25) {
                const double was = slack_ms, rate = v / std::chrono::duration<double>(now - checked_was).count();
                if (rate < hz * 0.988 && w * 4 > v && slack_ms > 0) {
                    ceiling = std::max(0.0, slack_ms - 2.0);
                    slack_ms = std::max(0.0, slack_ms - 4.0);
                    calm = 0;
                } else if (rate >= hz * 0.995) {
                    ++calm;
                    if (calm % 120 == 0) ceiling = std::min(slack_max, ceiling + 1.0);
                    if (calm % 5 == 0 && slack_ms < ceiling) slack_ms = std::min(ceiling, slack_ms + 1.0);
                }
                if (slack_ms != was) {
                    step_ms = nominal_ms;
                    if (tell)
                        std::fprintf(stderr, "[pace] room for late pictures %.0f -> %.0f ms (the game at %.1f a second, waited for the drawing thread at %u of %u vblanks)\n", was, slack_ms, rate, w, v);
                }
            }
        }
        const auto slack = std::chrono::duration_cast<C::duration>(std::chrono::duration<double, std::milli>(slack_ms));
        const C::time_point want = now + slack;  // where this picture would leave with exactly `slack` of room
        if (came != C::time_point{}) {
            const double gap = std::chrono::duration<double, std::milli>(now - came).count();
            if (gap > nominal_ms * 0.5 && gap < nominal_ms * 1.5) step_ms += (gap - step_ms) * 0.02;
            step_ms = std::clamp(step_ms, nominal_ms * 0.95, nominal_ms * 1.05);
        }
        came = now;
        if (next == C::time_point{} || now > next + period || next > want + 2 * period) {
            next = want;
            step_ms = nominal_ms;
        } else {
            const double err = std::chrono::duration<double, std::milli>(want - next).count();  // > 0: the pictures came later than planned
            const double pull = std::clamp(err * 0.05, -0.5, 0.5);
            next += std::chrono::duration_cast<C::duration>(std::chrono::duration<double, std::milli>(pull));
            if (next < now) next = now;  // later than the room: it leaves now, the grid goes on from here
        }
        while (now + std::chrono::microseconds(1500) < next) {  // sleep (1 ms timer) to just before it, then yield to the moment
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            now = C::now();
        }
        while (now < next) {
            std::this_thread::yield();
            now = C::now();
        }
        next += std::chrono::duration_cast<C::duration>(std::chrono::duration<double, std::milli>(step_ms));
    }
    if (last != C::time_point{}) {
        const double g = std::chrono::duration<double, std::milli>(now - last).count();
        const std::uint64_t n = g_present_gaps_seen.load(std::memory_order_relaxed);
        g_present_gaps[n % 256] = static_cast<float>(g);
        g_present_gaps_seen.store(n + 1, std::memory_order_release);
    }
    if (tell && last != C::time_point{}) {
        const double gap = std::chrono::duration<double, std::milli>(now - last).count();
        if (gap < 200) {
            sum += gap, sum2 += gap * gap, worst = std::max(worst, gap), ++count;
            if (std::fabs(gap - 1000.0 / hz) > 2.0) ++off;
            if (count == 1000) {
                const double mean = sum / count, spread = std::sqrt(std::max(0.0, sum2 / count - mean * mean));
                std::fprintf(stderr, "[pace] last 1000 presents (%s): gap %.2f ms on average, spread %.2f ms, longest %.1f ms, %u more than 2 ms off %.2f ms\n",
                             on ? "even" : "as they come", mean, spread, worst, off, 1000.0 / hz);
                sum = sum2 = worst = 0, count = off = 0;
            }
        }
    }
    last = now;
}

namespace post {
// The calls submit() makes after recording, in the same order (upload_data, the parameter records, finish, submit, the timestamps' map,
// the poll; then present()'s present and releases).
void run(Job &j) {
    const auto from = std::chrono::steady_clock::now();
    if (j.blit) {
        wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, j.blit_words, 32);
        if (j.blit_words[15] && g_smaa_params) wgpuQueueWriteBuffer(g_queue, g_smaa_params, 0, j.blit_words + 8, 32);
    }
    j.blit = false;
    if (j.writes) {
        wgpuQueueWriteBuffer(g_queue, j.data, 0, j.arena.data(), j.arena.size() * 4);
        if (j.shape_words) wgpuQueueWriteBuffer(g_queue, j.data, j.arena.size() * 4, j.shapes.data(), j.shape_words * 4);
        wgpuQueueWriteBuffer(g_queue, j.params, 0, j.records.data(), j.records.size() * kParamStride);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(j.enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(j.enc);
    if (j.map_batch >= 0) map_batch(static_cast<std::uint32_t>(j.map_batch));
    j.map_batch = -1;
    wgpuDevicePoll(g_device, false, nullptr);
    if (j.view) {
        pace_present();
        surface_present();
        wgpuTextureViewRelease(j.view);
        wgpuTextureRelease(j.texture);
    }
    j.enc = nullptr;
    j.view = nullptr;
    j.texture = nullptr;
    j.arena.clear();
    j.shapes.used = 0;
    j.shape_words = 0;
    j.records.clear();
    g_state->ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
    ++g_state->jobs;
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
void loop() {
#ifdef _WIN32  // the name shows in profilers and speedcheck (SetThreadDescription, Windows 10 1607 on, looked up so older systems still start)
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) set(GetCurrentThread(), L"ps2 submit");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "ps2 submit");
#endif
    std::unique_lock<std::mutex> lock(g_state->mutex);
    for (;;) {
        g_state->cv.wait(lock, [] { return g_state->busy; });
        lock.unlock();
        run(g_state->job);
        lock.lock();
        g_state->busy = false;
        g_state->cv.notify_all();
    }
}

void drain() {
    if (!g_state) return;
    std::unique_lock<std::mutex> lock(g_state->mutex);
    if (!g_state->busy) return;
    wt::Scope s(wt::kDrain);
    g_state->cv.wait(lock, [] { return !g_state->busy; });
}

// The job to fill: the last one is done, the thread exists.
Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });  // the last picture is submitted before the library is torn down
    }
    drain();
    return g_state->job;
}

void go() {
    std::lock_guard<std::mutex> lock(g_state->mutex);
    g_state->busy = true;
    g_state->cv.notify_all();
}
}  // namespace post

bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {
    if (!post::g_state) return false;
    ns = post::g_state->ns;
    jobs = post::g_state->jobs;
    return true;
}

WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(g_device, &d);
}

// make_buffer that reports whether the device could hold the buffer (an out-of-memory or validation error inside error scopes): nullptr when
// it could not, so a large optional buffer can be retried smaller instead of leaving an invalid buffer that ends the program at the next submit
// (integrated graphics with little video memory: "Not enough memory left" in wgpuDeviceCreateBuffer)
WGPUBuffer make_buffer_checked(std::uint64_t size, WGPUBufferUsage usage) {
    wgpuDevicePushErrorScope(g_device, WGPUErrorFilter_OutOfMemory);
    wgpuDevicePushErrorScope(g_device, WGPUErrorFilter_Validation);
    WGPUBuffer b = make_buffer(size, usage);
    struct Pop { bool done = false, failed = false; } pops[2];
    for (Pop &pop : pops) {
        WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView, void *u, void *) {
            Pop &p = *static_cast<Pop *>(u);
            p.failed = status == WGPUPopErrorScopeStatus_Success && type != WGPUErrorType_NoError;
            p.done = true;
        };
        cb.userdata1 = &pop;
        wgpuDevicePopErrorScope(g_device, cb);
    }
    for (int i = 0; i < 1000 && !(pops[0].done && pops[1].done); ++i) pump();
    if (pops[0].failed || pops[1].failed) {
        if (b) wgpuBufferRelease(b);
        return nullptr;
    }
    return b;
}

// ---- SMAA (option bit 4) ----------------------------------------------------------------------------------------------------------------
// Three compute passes of blit.wgsl (smaa_edges, smaa_weights, smaa_blend) before the present pass, on the picture in the scratch buffer
// at its inner resolution; the blit then reads the result instead of the picture. Their buffer: edges, blend weights and two results (this
// picture and the last one, for the temporal anti-aliasing and the blend of two fields), `field` words each, then SMAA's two tables.
namespace smaa {
constexpr std::uint32_t kAreaWords = AREATEX_WIDTH * AREATEX_HEIGHT, kSearchWords = SEARCHTEX_WIDTH * SEARCHTEX_HEIGHT;
WGPUBindGroupLayout layout = nullptr;
WGPUComputePipeline pipelines[3] = {};
WGPUBuffer buffer = nullptr, dummy = nullptr;  // dummy: the blit's binding 2 until SMAA is first used
std::uint64_t capacity = 0;                    // words of `buffer`
std::uint32_t field = 0;                       // the slot size the tables were placed for
WGPUBindGroup group = nullptr;
bool run = false;  // the next present pass is preceded by SMAA, for a picture of width x height
std::uint32_t width = 0, height = 0;
bool last_ran = false;  // the last picture went through SMAA (its result is in the other slot), at last_w x last_h
std::uint32_t last_w = 0, last_h = 0;
std::uint32_t last_blend = 0;  // word 4 of the last picture's present pass (present_again shows it again)
bool warned = false;

void reset_group() {
    if (group) wgpuBindGroupRelease(group);
    group = nullptr;
    last_ran = false;
}

// the pipelines, from the blit's shader module (when its text has them)
void make_pipelines(WGPUShaderModule module, bool has_smaa) {
    for (WGPUComputePipeline &p : pipelines) {
        if (p) wgpuComputePipelineRelease(p);
        p = nullptr;
    }
    if (!has_smaa) return;
    if (!layout) {
        WGPUBindGroupLayoutEntry le[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        le[0].binding = 0;
        le[0].visibility = WGPUShaderStage_Compute;
        le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[1].binding = 3;
        le[1].visibility = WGPUShaderStage_Compute;
        le[1].buffer.type = WGPUBufferBindingType_Storage;
        le[2].binding = 4;
        le[2].visibility = WGPUShaderStage_Compute;
        le[2].buffer.type = WGPUBufferBindingType_Uniform;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 3;
        ld.entries = le;
        layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    }
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &layout;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    const char *names[3] = {"smaa_edges", "smaa_weights", "smaa_blend"};
    for (int i = 0; i < 3; ++i) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = pl;
        cd.compute.module = module;
        cd.compute.entryPoint = WGPUStringView{names[i], std::strlen(names[i])};
        pipelines[i] = wgpuDeviceCreateComputePipeline(g_device, &cd);
    }
    wgpuPipelineLayoutRelease(pl);
}

const std::vector<std::uint32_t> &tables() {
    static std::vector<std::uint32_t> words;
    if (words.empty()) {
        words.resize(kAreaWords + kSearchWords);
        for (std::uint32_t i = 0; i < kAreaWords; ++i) words[i] = areaTexBytes[i * 2] | (static_cast<std::uint32_t>(areaTexBytes[i * 2 + 1]) << 8);
        for (std::uint32_t i = 0; i < kSearchWords; ++i) words[kAreaWords + i] = searchTexBytes[i];
    }
    return words;
}
}  // namespace smaa

// The blit's bind group: the scratch buffer, its parameters and SMAA's results (or a stand-in before SMAA is first used).
void make_blit_group() {
    if (!g_blit_layout || !g_blit_params || !g_scratch) return;
    if (!smaa::dummy) smaa::dummy = make_buffer(16, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    if (g_blit_group) wgpuBindGroupRelease(g_blit_group);
    WGPUBindGroupEntry be[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    be[0].binding = 0;
    be[0].buffer = g_scratch;
    be[0].size = WGPU_WHOLE_SIZE;
    be[1].binding = 1;
    be[1].buffer = g_blit_params;
    be[1].size = 32;
    be[2].binding = 2;
    be[2].buffer = smaa::buffer ? smaa::buffer : smaa::dummy;
    be[2].size = WGPU_WHOLE_SIZE;
    WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = g_blit_layout;
    bd.entryCount = 3;
    bd.entries = be;
    g_blit_group = wgpuDeviceCreateBindGroup(g_device, &bd);
}

// The present pass's words from present()'s (`raw`, 8 words): with option bit 4 the picture and the last one become SMAA's results, and
// words 8 to 15 are SMAA's parameters (15: SMAA runs). Called on the drawing thread with the submit thread idle (after post::drain()).
std::atomic<bool> g_detail{os::env("PS2_DETAIL") == "1"};   // set_detail (tests: PS2_DETAIL_TEST=1, F7; PS2_DETAIL=1 starts on)
bool crop_film();   // (below, with picture_aspect)
void fill_blit(const std::uint32_t raw[8], std::uint32_t out[16]) {
    std::memcpy(out, raw, 32);
    if (crop_film()) out[7] |= 1u << 24;   // kCropFilm
    if (g_detail.load(std::memory_order_relaxed)) out[7] |= 1u << 25;   // the detail look (blit.wgsl detail_look; tests: F7)
    std::memset(out + 8, 0, 32);
    std::memcpy(g_last_raw, raw, 32);
    smaa::run = false;
    if (!(raw[7] & 16u)) {
        smaa::last_ran = false;
        return;
    }
    out[7] &= ~16u;
    const std::uint32_t w = raw[0], h = raw[1];
    if (!smaa::pipelines[2] || !smaa::layout || w == 0 || h == 0) return;
    const std::uint64_t field = (static_cast<std::uint64_t>(w) * h + 255u) & ~255ull;
    const std::uint64_t words = 4 * field + smaa::kAreaWords + smaa::kSearchWords;
    if ((g_max_binding_bytes && words * 4 > g_max_binding_bytes) || words > 0xffffffffull) {
        if (!smaa::warned) std::fprintf(stderr, "[gpu] SMAA: a %ux%u picture needs %llu MB, more than this card binds: SMAA off\n", w, h, static_cast<unsigned long long>(words * 4 >> 20));
        smaa::warned = true;
        smaa::last_ran = false;
        return;
    }
    if (!g_smaa_params) g_smaa_params = make_buffer(32, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    if (words > smaa::capacity) {
        if (smaa::buffer) wgpuBufferRelease(smaa::buffer);
        smaa::buffer = make_buffer(words * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        smaa::capacity = words;
        smaa::field = 0;
        smaa::reset_group();
        make_blit_group();
        std::fprintf(stderr, "[gpu] SMAA on: %ux%u, %llu MB\n", w, h, static_cast<unsigned long long>(words * 4 >> 20));
    }
    if (field != smaa::field) {
        const std::vector<std::uint32_t> &t = smaa::tables();
        wgpuQueueWriteBuffer(g_queue, smaa::buffer, 4 * field * 4, t.data(), t.size() * 4);
        smaa::field = static_cast<std::uint32_t>(field);
        smaa::last_ran = false;
    }
    if (!smaa::group) {
        WGPUBindGroupEntry be[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding = 0;
        be[0].buffer = g_scratch;
        be[0].size = WGPU_WHOLE_SIZE;
        be[1].binding = 3;
        be[1].buffer = smaa::buffer;
        be[1].size = WGPU_WHOLE_SIZE;
        be[2].binding = 4;
        be[2].buffer = g_smaa_params;
        be[2].size = 32;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = smaa::layout;
        bd.entryCount = 3;
        bd.entries = be;
        smaa::group = wgpuDeviceCreateBindGroup(g_device, &bd);
    }
    const std::uint32_t f = smaa::field, slot = raw[2] >= g_copy_words + g_field_words ? 1u : 0u;
    out[2] = 2 * f + slot * f;
    out[3] = 2 * f + (1 - slot) * f;
    if (!(smaa::last_ran && smaa::last_w == w && smaa::last_h == h)) out[4] &= ~3u;  // the other result is not the last picture's
    smaa::last_blend = out[4];
    out[7] |= 16u;
    const std::uint32_t params[8] = {w, h, raw[2], out[2], f, 0u, 0u, 1u};
    std::memcpy(out + 8, params, 32);
    smaa::run = true;
    smaa::width = w;
    smaa::height = h;
    smaa::last_ran = true;
    smaa::last_w = w;
    smaa::last_h = h;
}

// SMAA's three passes, before the present pass that reads their result
void encode_smaa(WGPUCommandEncoder enc) {
    if (!smaa::run || !smaa::group) return;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    wgpuComputePassEncoderSetBindGroup(pass, 0, smaa::group, 0, nullptr);
    for (WGPUComputePipeline p : smaa::pipelines) {
        wgpuComputePassEncoderSetPipeline(pass, p);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (smaa::width + 7) / 8, (smaa::height + 7) / 8, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
}

WGPUBindGroup make_group(WGPUBuffer params, WGPUBuffer data) {
    WGPUBindGroupEntry e[8] = {};
    WGPUBuffer buffers[8] = {g_vram, g_tables, params, data, g_clut, g_scratch, g_cache, g_decoded};
    for (int i = 0; i < 8; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 8;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g_device, &d);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
    g_group = make_group(g_params, g_data);
}

// The data buffer holds the arena and then the frame's shape records (g_shapes): the raster commands' parameter word 1 (where their records start)
// gets the arena's size added. Called once per submit, after the tile jobs are placed (they add to the arena).
void place_shapes() {
    const std::uint32_t base = static_cast<std::uint32_t>(g_arena.size());
    for (const std::uint32_t p : g_shape_params) g_param_records[p][1] += base;
    g_shape_params.clear();
}

// One write each: the arena, and the shape records right after it, from where draw() put them.
void upload_data() {
    wt::write(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
    if (g_shapes.begin) wt::write(g_queue, g_data, g_arena.size() * 4, g_shapes.words.data(), g_shapes.begin * 4);
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>((g_arena.size() + g_shapes.begin) * 4, 16);
    if (data_bytes > g_data_size) {
        if (g_data) wgpuBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) wgpuBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

// The shape the picture is shown in, in a window of w x h pixels: 4:3 (the console's TV), 16:9 (--widescreen, or F3) or the window's own
// shape (stretch, F3). The picture is centered at the largest size of that shape the window holds.
// While a film plays (most of the shown picture uploaded by the processor, display_params) a 16:9 or stretched picture goes back to
// 4:3 with bars at the sides: the films are made for 4:3 and the widescreen patches only widen the 3D camera.
std::atomic<std::uint64_t> g_film_until{0};
bool film_showing() {
    static const bool on = os::env("PS2_FILM_4_3") != "0";
    return on && g_film_until.load(std::memory_order_relaxed) > g_seen_frame.load(std::memory_order_relaxed);
}

// 16:9 as the HD Remaster (F3 "16:9"): films fill the 16:9 picture, cut at the top and the bottom (blit.wgsl, kCropFilm), as the
// Remaster shows them. "16:9 (bars on films and 2D)": films and 2D-only screens in 4:3 with bars at the sides.
constexpr std::uint32_t kCropFilm = 1u << 24;   // blit options: the 4:3 picture cut to 16:9 (the middle 3/4 of its lines)
bool crop_film() { return g_options.widescreen && !g_options.wide_bars && !g_options.stretch && film_showing(); }
float picture_aspect(float w, float h) {
    if (g_options.widescreen && g_options.wide_bars && !g_options.stretch && (film_showing() || ps2::gs::screen_2d())) return 4.0f / 3.0f;   // films; 2D-only screens (gs.cpp)
    if (g_options.stretch && w > 0.0f && h > 0.0f) return w / h;
    return g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
}

// The picture onto the window's texture: the blit (blit.wgsl) and the overlay panel, one render pass. With `pipeline` (PS2_BLIT_CHECK)
// that present pass instead of g_blit, and no overlay.
void encode_present(WGPUCommandEncoder enc, WGPUTextureView view, const WGPUPassTimestampWrites *timestamps, WGPURenderPipeline pipeline = nullptr) {
    if (!pipeline) encode_smaa(enc);
    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = view;
    color.loadOp = WGPULoadOp_Clear;
    color.storeOp = WGPUStoreOp_Store;
    color.clearValue = WGPUColor{0.0, 0.0, 0.0, 1.0};
    WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    rd.colorAttachmentCount = 1;
    rd.colorAttachments = &color;
    rd.timestampWrites = timestamps;
    WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
    const float w = static_cast<float>(g_surface_width), h = static_cast<float>(g_surface_height);
    const float aspect = picture_aspect(w, h);
    const float vw = std::min(w, h * aspect), vh = vw / aspect;
    wgpuRenderPassEncoderSetViewport(rp, (w - vw) * 0.5f, (h - vh) * 0.5f, vw, vh, 0.0f, 1.0f);
    wgpuRenderPassEncoderSetPipeline(rp, pipeline ? pipeline : g_blit);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, g_blit_group, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    if (!pipeline && g_overlay.on && g_overlay.group && g_surface_width && g_surface_height) {
        // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
        const std::uint32_t ox = std::min(g_overlay.x, g_surface_width - 1), oy = std::min(g_overlay.y, g_surface_height - 1);
        const std::uint32_t ow = std::min(g_overlay.width, g_surface_width - ox), oh = std::min(g_overlay.height, g_surface_height - oy);
        wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
        wgpuRenderPassEncoderSetPipeline(rp, g_overlay.pipeline);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_overlay.group, 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    }
    wgpuRenderPassEncoderEnd(rp);
    wgpuRenderPassEncoderRelease(rp);
}

// PS2_BLIT_CHECK: the present pass of g_blit and of g_blit_ref into two textures of the window's size, read back and compared byte by byte.
// Runs after a profiled submit has finished, so the picture and present()'s parameters are the ones the window just got.
void blit_check() {
    const std::uint32_t w = g_surface_width, h = g_surface_height;
    if (!g_blit_ref || !w || !h) return;
    const std::uint32_t row = (w * 4 + 255) / 256 * 256;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size = {w, h, 1};
    td.format = g_surface_format;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
    WGPUTexture tex[2] = {wgpuDeviceCreateTexture(g_device, &td), wgpuDeviceCreateTexture(g_device, &td)};
    WGPUBuffer read = make_buffer(static_cast<std::uint64_t>(row) * h * 2, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    for (int i = 0; i < 2; ++i) {
        WGPUTextureView v = wgpuTextureCreateView(tex[i], nullptr);
        encode_present(enc, v, nullptr, i ? g_blit_ref : g_blit);
        wgpuTextureViewRelease(v);
        WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture = tex[i];
        WGPUTexelCopyBufferInfo dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer = read;
        dst.layout.offset = static_cast<std::uint64_t>(row) * h * i;
        dst.layout.bytesPerRow = row;
        dst.layout.rowsPerImage = h;
        const WGPUExtent3D size = {w, h, 1};
        wgpuCommandEncoderCopyTextureToBuffer(enc, &src, &dst, &size);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuBufferMapAsync(read, WGPUMapMode_Read, 0, static_cast<std::uint64_t>(row) * h * 2, cb);
    wait_until(done);
    if (const auto *b = static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(read, 0, static_cast<std::size_t>(row) * h * 2))) {
        std::uint64_t differ = 0, hash = 1469598103934665603ull;
        int most = 0;
        std::uint32_t fx = 0, fy = 0;
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::uint8_t *a = b + static_cast<std::size_t>(row) * y, *r = a + static_cast<std::size_t>(row) * h;
            for (std::uint32_t x = 0; x < w; ++x) {
                bool d = false;
                for (int k = 0; k < 4; ++k) {
                    const int diff = std::abs(int(a[x * 4 + k]) - int(r[x * 4 + k]));
                    if (diff) d = true, most = std::max(most, diff);
                    hash = (hash ^ a[x * 4 + k]) * 1099511628211ull;
                }
                if (d && !differ++) fx = x, fy = y;
            }
        }
        std::fprintf(stderr, "[blit-check] frame %llu: %llu of %u window pixels differ (largest %d, first at %u %u), picture hash %016llx, look %u\n",
                     static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(differ), w * h, most, fx, fy,
                     static_cast<unsigned long long>(hash), post::g_blit[7]);
    }
    wgpuBufferUnmap(read);
    wgpuBufferRelease(read);
    wgpuTextureRelease(tex[0]);
    wgpuTextureRelease(tex[1]);
}

// PS2_PRESENT_SHOT=<frame>[,<frame>...]:<prefix> (tests): the picture as the window gets it (the present pass: SMAA, the look, the
// reduction or enlargement to the window, the overlay) at those frames, written to <prefix>_<frame>.ppm. The frames that --frames-dir
// writes are the GS's picture before that pass, so they cannot show a fault of the pass itself (2026-12-20: a picture bigger than the
// window, as on a 1600x900 screen at 3x or on the Steam Deck, goes through reduced_scene in blit.wgsl, which no window here used).
void present_shot() {
    static const std::string spec = os::env("PS2_PRESENT_SHOT");
    if (spec.empty()) return;
    static std::vector<std::uint64_t> frames;
    static std::string prefix;
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        const std::size_t colon = spec.find(':');  // the first: the prefix may be a Windows path with its own
        if (colon == std::string::npos || colon < 1) return;
        prefix = spec.substr(colon + 1);
        std::string list = spec.substr(0, colon);
        for (std::size_t at = 0; at < list.size();) {
            const std::size_t comma = list.find(',', at);
            frames.push_back(std::strtoull(list.substr(at, comma - at).c_str(), nullptr, 10));
            at = comma == std::string::npos ? list.size() : comma + 1;
        }
    }
    const std::uint64_t f = frame_count();
    if (std::find(frames.begin(), frames.end(), f) == frames.end()) return;
    const std::uint32_t w = g_surface_width, h = g_surface_height;
    if (!w || !h) return;
    post::drain();
    const std::uint32_t row = (w * 4 + 255) / 256 * 256;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size = {w, h, 1};
    td.format = g_surface_format;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
    WGPUTexture tex = wgpuDeviceCreateTexture(g_device, &td);
    WGPUBuffer read = make_buffer(static_cast<std::uint64_t>(row) * h, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUTextureView v = wgpuTextureCreateView(tex, nullptr);
    encode_present(enc, v, nullptr);
    wgpuTextureViewRelease(v);
    WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = tex;
    WGPUTexelCopyBufferInfo dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = read;
    dst.layout.bytesPerRow = row;
    dst.layout.rowsPerImage = h;
    const WGPUExtent3D size = {w, h, 1};
    wgpuCommandEncoderCopyTextureToBuffer(enc, &src, &dst, &size);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuBufferMapAsync(read, WGPUMapMode_Read, 0, static_cast<std::uint64_t>(row) * h, cb);
    wait_until(done);
    if (const auto *b = static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(read, 0, static_cast<std::size_t>(row) * h))) {
        const bool bgra = g_surface_format == WGPUTextureFormat_BGRA8Unorm || g_surface_format == WGPUTextureFormat_BGRA8UnormSrgb;
        const std::string path = prefix + "_" + std::to_string(f) + ".ppm";
        if (std::FILE *out = os::open(path, "wb")) {
            std::fprintf(out, "P6\n%u %u\n255\n", w, h);
            std::vector<std::uint8_t> line(static_cast<std::size_t>(w) * 3);
            for (std::uint32_t y = 0; y < h; ++y) {
                const std::uint8_t *p = b + static_cast<std::size_t>(row) * y;
                for (std::uint32_t x = 0; x < w; ++x) {
                    line[x * 3 + 0] = p[x * 4 + (bgra ? 2 : 0)];
                    line[x * 3 + 1] = p[x * 4 + 1];
                    line[x * 3 + 2] = p[x * 4 + (bgra ? 0 : 2)];
                }
                std::fwrite(line.data(), 1, line.size(), out);
            }
            std::fclose(out);
            std::fprintf(stderr, "[gpu] present shot %s (%ux%u, picture %ux%u, look %u)\n", path.c_str(), w, h, post::g_blit[0], post::g_blit[1], post::g_blit[7]);
        }
    }
    wgpuBufferUnmap(read);
    wgpuBufferRelease(read);
    wgpuTextureRelease(tex);
}

// PS2_GPU_PROFILE in a window also times the picture's render pass (blit and overlay), as a line "present" after the frame's commands.
void profile_submit(WGPUTextureView present_view) {
    constexpr std::uint32_t kMax = 2048;
    if (!g_profile_queries) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kMax * 2;
        g_profile_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_profile_resolve = make_buffer(kMax * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_profile_read = make_buffer(kMax * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    ensure_capacity();
    upload_data();
    wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(g_commands.size(), kMax));
    for (std::uint32_t i = 0; i < g_commands.size(); ++i) {
        const Command &c = g_commands[i];
        ++g_dispatches[c.pipeline];  // as submit() counts them: present() skips an unchanged picture by these counts
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = i * 2;
        writes.endOfPassWriteIndex = i * 2 + 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (i < n) cd.timestampWrites = &writes;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
        const std::uint32_t offset = c.param * kParamStride;
        wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    const std::uint32_t timed = n + (present_view && n < kMax ? 1u : 0u);
    if (timed > n) {
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = n * 2;
        writes.endOfPassWriteIndex = n * 2 + 1;
        encode_present(enc, present_view, &writes);
    } else if (present_view) {
        encode_present(enc, present_view, nullptr);
    }
    if (timed) {
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, timed * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, timed * 16);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (timed) {
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, timed * 16, cb);
        wait_until(done);
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, timed * 16));
        std::size_t info = 0;
        for (std::uint32_t i = 0; t && i < n; ++i) {
            while (info < g_command_info.size() && g_command_info[info].index < i) ++info;
            std::fprintf(g_profile_out, "%llu %u %s %llu %u %u", static_cast<unsigned long long>(frame_count()), i, kEntryPoints[g_commands[i].pipeline],
                         static_cast<unsigned long long>(t[i * 2 + 1] > t[i * 2] ? static_cast<std::uint64_t>(static_cast<double>(t[i * 2 + 1] - t[i * 2]) * g_ts_ns_per_tick) : 0), g_commands[i].x, g_commands[i].y);
            if (info < g_command_info.size() && g_command_info[info].index == i)
                for (std::uint32_t v : g_command_info[info].values) std::fprintf(g_profile_out, " %u", v);
            std::fprintf(g_profile_out, "\n");
        }
        if (t && timed > n)
            std::fprintf(g_profile_out, "%llu %u present %llu %u %u %u %u %u %u\n", static_cast<unsigned long long>(frame_count()), n,
                         static_cast<unsigned long long>(t[n * 2 + 1] > t[n * 2] ? static_cast<std::uint64_t>(static_cast<double>(t[n * 2 + 1] - t[n * 2]) * g_ts_ns_per_tick) : 0), g_surface_width, g_surface_height, post::g_blit[0],
                         post::g_blit[1], post::g_blit[4], post::g_blit[7]);  // window size, picture size, blend of two fields, look
        wgpuBufferUnmap(g_profile_read);
    }
    if (present_view) blit_check();
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

void bench_capture() {
    BenchSubmit &sub = g_bench.subs.emplace_back();
    sub.commands = g_commands;
    sub.params.resize(g_param_records.size() * (kParamStride / 4));
    if (!g_param_records.empty()) std::memcpy(sub.params.data(), g_param_records.data(), g_param_records.size() * kParamStride);
    sub.arena.assign(g_arena.data(), g_arena.data() + g_arena.size());
    sub.arena.insert(sub.arena.end(), g_shapes.words.data(), g_shapes.words.data() + g_shapes.begin);  // as the chip gets them (place_shapes)
    sub.info = std::move(g_bench_info);
    g_bench_info.clear();
}

// Browsers copy writes above about 1 MiB through a slower path, so large uploads go in pieces.
void submit(WGPUTextureView present_view = nullptr) {
    const auto write_blit = [] {  // present()'s parameters, when this submit does not hand them to the job
        if (!post::g_blit_pending) return;
        post::drain();
        wt::write(g_queue, g_blit_params, 0, post::g_blit, 32);
        if (post::g_blit[15] && g_smaa_params) wt::write(g_queue, g_smaa_params, 0, post::g_blit + 8, 32);
        post::g_blit_pending = false;
    };
    if (g_commands.empty() && !present_view
        && !(g_live && hw::live_pending())
        ) {
        write_blit();
        return;
    }
    post::drain();  // the last hand-over is submitted (and its picture presented) before anything of this one reaches the queue
    finish_tiles(true);  // the helper's lists go into the arena before it is measured, copied or uploaded
    place_shapes();
    if (g_bench.capturing) bench_capture();
    if (g_profile_out && g_timestamps && frame_count() >= g_profile_from && frame_count() < g_profile_to) {
        write_blit();
        post::g_presented_async = false;
        profile_submit(present_view);
        return;
    }
    ensure_capacity();
    const bool card_work = g_live && hw::live_pending();
    if (card_work) hw::live_prepare();
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            ++g_hitch_now.commands[c.pipeline];
            g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
        }
        g_hitch_now.arena_bytes += (g_arena.size() + g_shapes.begin) * 4;
        ++g_hitch_now.submits;
    }
    // the submit thread takes the writes, finish, submit and present (post above); a present only with its surface texture (present())
    const bool async = post::enabled() && !g_live && !hwcache::g_on && !ps2::hitch::on() && !g_bench.configured && !hw::g_memlog
        && (!present_view || post::g_present_texture);
    post::g_presented_async = false;
    const bool post_writes = async && post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    if (!post_blit) write_blit();  // first, as present() did before
    if (!post_writes) {
        upload_data();
        wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    }
    if (g_timestamps) {
        wt::Scope s(wt::kCopy);
        read_batches();
    }
    // this submit's slot in the batch being filled; none (not timed) while that batch is still out being read
    std::uint32_t ts_slot = 0;
    int ts_complete = -1;   // the batch this submit fills up: mapped after the submit
    bool measure = false;
    if (g_timestamps && !card_work) {
        const std::uint32_t b = g_ts_batch;
        int st = g_ts_state[b].load(std::memory_order_acquire);
        if (st == 0) g_ts_state[b].store(st = 1, std::memory_order_release), g_ts_fill[b] = 0;
        if (st == 1) {
            measure = true;
            ts_slot = b * kTsBatch + g_ts_fill[b]++;
            if (g_ts_fill[b] == kTsBatch) {
                ts_complete = static_cast<int>(b);
                g_ts_state[b].store(2, std::memory_order_release);
                g_ts_batch = (b + 1) % kTsBatches;
            }
        }
    }
    if (wt::g_on) ++wt::g_submits;
    WGPUCommandEncoder enc;
    {
        wt::Scope s(wt::kEncoder);
        enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    }
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT, present_writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    writes.querySet = present_writes.querySet = g_queries;
    writes.beginningOfPassWriteIndex = ts_slot * kTsSlotQueries;
    writes.endOfPassWriteIndex = ts_slot * kTsSlotQueries + 1;
    present_writes.beginningOfPassWriteIndex = ts_slot * kTsSlotQueries + 2;
    present_writes.endOfPassWriteIndex = ts_slot * kTsSlotQueries + 3;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (measure) cd.timestampWrites = &writes;
    WGPUComputePassEncoder pass;
    {
        wt::Scope s(wt::kBeginPass);
        pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    }
    Pipeline current = kPipelines;
    // The program is set again whenever the next command's is another one: a batch kept per strip, with mipmaps or in another version
    // (pipeline_of) runs another draw program than the batch before it. (Until 21/12 evening a version was set only after a command of
    // another kind: two draw batches in a row both ran the first one's version, which broke Zanarkand's descent once the versions left
    // out the code of other shapes.)
    WGPUComputePipeline current_program = nullptr;
    ++g_submits;
    ++g_total_passes;
    static const unsigned skip = [] {  // PS2_GPU_SKIP=raster,snapshot: leave these kinds of work out (the picture is wrong; only to see what they cost)
        unsigned mask = 0;
        const std::string list = os::env("PS2_GPU_SKIP");
        for (int k = 0; k < kPipelines && !list.empty(); ++k)
            if (list.find(kEntryPoints[k]) != std::string::npos) mask |= 1u << k;
        return mask;
    }();
    std::uint32_t command_index = 0;
    for (const Command &c : g_commands) {
        if (card_work && hw::live_before(command_index)) {  // the card's work that goes before this command (the order of the command stream)
            pass = hw::live_encode(enc, command_index, pass);  // may go on in this compute pass or end it
            if (!pass) pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
            current = kPipelines;
            current_program = nullptr;
        }
        ++command_index;
        ++g_dispatches[c.pipeline];
        if (skip & (1u << c.pipeline)) continue;
        const WGPUComputePipeline program = pipeline_of(c);
        if (c.pipeline != current || program != current_program) {
            wt::Scope s(wt::kSetPipeline);
            wgpuComputePassEncoderSetPipeline(pass, program);
            current = c.pipeline;
            current_program = program;
        }
        const std::uint32_t offset = c.param * kParamStride;
        {
            wt::Scope s(wt::kSetGroup);
            wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        }
        wt::Scope s(wt::kDispatch);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    if (card_work) pass = hw::live_encode(enc, ~0u, pass);
    if (pass) {
        wt::Scope s(wt::kEndPass);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (present_view) {
        wt::Scope s(wt::kRenderPass);
        encode_present(enc, present_view, measure ? &present_writes : nullptr);
    }
    if (measure) {   // the slot's 4 stamps (the present's are 0 without a present: resolved as written, not counted)
        const std::uint32_t b = ts_slot / kTsBatch, i = ts_slot % kTsBatch;
        wgpuCommandEncoderResolveQuerySet(enc, g_queries, ts_slot * kTsSlotQueries, present_view ? 4 : 2, g_query_resolve, ts_slot * 256ull);
        if (!present_view) wgpuCommandEncoderClearBuffer(enc, g_query_resolve, ts_slot * 256ull + 16, 16);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_query_resolve, ts_slot * 256ull, g_query_read[b], i * 32ull, 32);
    }
    if (async) {
        post::Job &j = post::slot();
        j.enc = enc;
        j.measure = measure;
        j.map_batch = ts_complete;
        j.data = g_data;
        j.params = g_params;
        if (present_view) j.view = present_view, j.texture = post::g_present_texture;
        j.writes = post_writes;
        j.blit = post_blit;
        if (post_blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        if (post_writes) {
        if (wt::g_on) wt::g_bytes += (g_arena.size() + g_shapes.begin) * 4 + g_param_records.size() * kParamStride;
        // the frame's words go with the job and the drawing thread goes on with the job's emptied ones from last time
        std::swap(j.arena, g_arena);
        std::swap(j.records, g_param_records);
        j.shape_words = g_shapes.begin;
        if (g_shapes.begin) {
            const std::size_t open = g_shapes.size();  // the open batch's records stay here, at the front (as Shapes::restart)
            std::swap(j.shapes, g_shapes.words);
            g_shapes.words.used = 0;
            if (open) g_shapes.words.append(j.shapes.data() + j.shape_words, open);
            g_shapes.begin = 0;
        }
        }
        post::go();
        post::g_presented_async = present_view != nullptr;
    } else {
    const std::uint64_t t_finish = g_live ? hw::live_clock() : 0;  // PS2_GPU_HW_TIME=1 times wgpu's finish and submit
    WGPUCommandBuffer cmd;
    {
        wt::Scope s(wt::kFinish);
        cmd = wgpuCommandEncoderFinish(enc, nullptr);
    }
    const std::uint64_t t_submit = g_live ? hw::live_clock() : 0;
    {
        wt::Scope s(wt::kSubmit);
        wgpuQueueSubmit(g_queue, 1, &cmd);
    }
    if (g_live) hw::live_wgpu_time(card_work, t_finish, t_submit, hw::live_clock());
    {
        wt::Scope s(wt::kSubmit);  // the releases belong to the submit's cost (wgpu frees the recorded commands here)
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    if (wt::g_on) --wt::g_calls[wt::kSubmit];
    if (g_live) hw::live_submitted();
    hw::memlog_tick(g_instance, g_queue, frame_count());  // PS2_GPU_HW_MEMLOG=<n>
    if (ts_complete >= 0) {
        wt::Scope s(wt::kCopy);
        map_batch(static_cast<std::uint32_t>(ts_complete));
    }
    {
        wt::Scope s(wt::kPoll);
#ifdef __EMSCRIPTEN__
        wgpuInstanceProcessEvents(g_instance);
#else
        wgpuDevicePoll(g_device, false, nullptr);
#endif
    }
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

bool readback_log_enabled() {
    static const bool enabled = std::getenv("PS2_READBACK_LOG") != nullptr;
    return enabled;
}

bool log_slow_readback(double ms) {
    if (ms < 10.0) return false;
    static std::uint64_t slow_reads = 0;
    ++slow_reads;
    return slow_reads <= 20 || slow_reads % 100 == 0;
}

// every read back, for the line at the end of a run (2026-12-21: Final Fantasy X's title reads the picture back and was slow on Tiago's
// AMD under Proton; the log now says how often and how long)
std::uint64_t g_readbacks = 0;
double g_readback_ms = 0, g_readback_worst = 0;
void read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0) {
    post::drain();
    const bool diagnose = readback_log_enabled();
    const auto started = std::chrono::steady_clock::now();
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, g_readback, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *flag, void *) {
        if (status != WGPUMapAsyncStatus_Success) std::fprintf(stderr, "[gpu] map failed %d\n", static_cast<int>(status));
        *static_cast<bool *>(flag) = true;
    };
    const auto submitted = diagnose ? std::chrono::steady_clock::now() : started;
    cb.userdata1 = &done;
    wt::Scope s(wt::kWait);
    wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    wait_until(done);
    const auto ready = diagnose ? std::chrono::steady_clock::now() : started;
    const void *mapped = wgpuBufferGetConstMappedRange(g_readback, 0, bytes);
    if (mapped) std::memcpy(out, mapped, bytes);
    wgpuBufferUnmap(g_readback);
    {
        const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        ++g_readbacks, g_readback_ms += took, g_readback_worst = std::max(g_readback_worst, took);
    }
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(ready - started).count())) std::fprintf(stderr, "[readback] sync frame %llu bytes %llu: encode/submit %.3f ms, map-wait %.3f ms, copy %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(bytes),
        std::chrono::duration<double, std::milli>(submitted - started).count(),
        std::chrono::duration<double, std::milli>(ready - submitted).count(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ready).count());
}

void wait_gpu() {
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

void bench_start() {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    g_bench.vram_copy = make_buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_vram, 0, g_bench.vram_copy, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_bench.capturing = true;
    if (hw::enabled()) hw::capture_begin();
    g_bench.subs.clear();
    g_bench_info.clear();
    std::fprintf(stderr, "[bench] capturing the chip work of vblank %llu (game frame %llu)\n", static_cast<unsigned long long>(g_bench.vblank),
                 static_cast<unsigned long long>(frame_count()));
}

struct BenchBuffers {
    WGPUBuffer params = nullptr, data = nullptr;
    WGPUBindGroup group = nullptr;
};

// Per submit and command: 1 for a drawing run of sprites only that spans a good part of the screen (the glow, blur and copy passes of lane glow), else 0.
std::vector<std::vector<char>> g_bench_glow;

// Encodes `reps` copies of the frame (restore memory, then every captured submit as one compute pass) minus the kinds of work in `skip`, submits them all at once and
// returns the milliseconds per copy.
double bench_time(const std::vector<BenchBuffers> &bufs, unsigned skip, unsigned reps, bool restore, int size_filter = 0) {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    std::vector<WGPUCommandBuffer> cmds;
    for (unsigned r = 0; r < reps; ++r) {
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        if (restore) wgpuCommandEncoderCopyBufferToBuffer(enc, g_bench.vram_copy, 0, g_vram, 0, bytes);
        for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
            Pipeline current = kPipelines;
            WGPUComputePipeline current_program = nullptr;   // (as encode: set again whenever it is another program)
            for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                const Command &c = g_bench.subs[i].commands[n];
                if (skip & (1u << c.pipeline)) continue;
                if (size_filter && size_filter <= 2 && c.pipeline == kRaster && ((c.x * c.y <= 8u) == (size_filter == 1))) continue;  // 1: leave out the small runs (8 tiles or fewer), 2: leave out the big ones
                if (size_filter >= 3 && c.pipeline == kRaster && (g_bench_glow[i][n] != 0) == (size_filter == 3)) continue;  // 3: leave out the full-screen sprite passes (lane glow), 4: leave out all the others
                const WGPUComputePipeline program = pipeline_of(c);
                if (c.pipeline != current || program != current_program) {
                    wgpuComputePassEncoderSetPipeline(pass, program);
                    current = c.pipeline;
                    current_program = program;
                }
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, bufs[i].group, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
            }
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
        }
        cmds.push_back(wgpuCommandEncoderFinish(enc, nullptr));
        wgpuCommandEncoderRelease(enc);
    }
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue, cmds.size(), cmds.data());
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (WGPUCommandBuffer c : cmds) wgpuCommandBufferRelease(c);
    return ms / reps;
}

// `count` copies of one command, alone in a pass, in one submit: milliseconds for the lot.
double bench_one(const BenchBuffers &buf, const Command &c, unsigned count) {
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
    const std::uint32_t offset = c.param * kParamStride;
    for (unsigned i = 0; i < count; ++i) {
        wgpuComputePassEncoderSetBindGroup(pass, 0, buf.group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuCommandEncoderRelease(enc);
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    wgpuCommandBufferRelease(cmd);
    return ms;
}

std::uint64_t fnv_hash(const std::vector<std::uint32_t> &words, std::size_t first, std::size_t count) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = first; i < first + count && i < words.size(); ++i) {
        h ^= words[i];
        h *= 1099511628211ull;
    }
    return h;
}

// PS2_GPU_BENCH_SHOT=<prefix> (with PS2_GPU_HW=1): writes the picture in the frame buffer after a replay to <prefix>-<tag>.ppm. PS2_GPU_BENCH_SHOT_FB=fbp,fbw,width,height picks the buffer (256,8,512,448).
void bench_shot(const char *tag) {
    const std::string prefix = os::env("PS2_GPU_BENCH_SHOT");
    if (prefix.empty()) return;
    unsigned fbp = 256, fbw = 8, w = 512, h = 448;
    if (const std::string spec = os::env("PS2_GPU_BENCH_SHOT_FB"); !spec.empty()) std::sscanf(spec.c_str(), "%u,%u,%u,%u", &fbp, &fbw, &w, &h);
    std::vector<std::uint32_t> rgba;
    std::uint32_t pw = 0, ph = 0;
    display(DisplaySource{fbp, fbw, PSMCT32, 0, 0, w, h, false}, rgba, pw, ph);
    if (std::FILE *f = os::open((prefix + "-" + tag + ".ppm").c_str(), "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", pw, ph);
        for (std::uint32_t c : rgba) {
            const unsigned char px[3] = {static_cast<unsigned char>(c), static_cast<unsigned char>(c >> 8), static_cast<unsigned char>(c >> 16)};
            std::fwrite(px, 1, 3, f);
        }
        std::fclose(f);
    }
}

std::uint64_t bytes_of_vram() { return static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale; }

// PS2_GPU_HW_CLASS=1 (with PS2_GPU_BENCH): sorts every shape of the captured frame into the classes of hw::shape_class
// (what a render pipeline could draw, and why not), counts shapes, covered pixels and drawing runs per class, and measures what the compute path
// spends on each class: the replay is timed again with that class's shapes made invisible (their screen box is emptied, so the drawing program
// skips them at the first test; the walk through the tile lists stays). The difference to the unchanged replay is the class's chip time.
void bench_classes(const std::vector<BenchBuffers> &bufs, unsigned reps) {
    const int kinds = hw::class_count();
    struct Total {
        std::uint64_t shapes = 0, runs = 0, only = 0;
        double area = 0, ms = 0, ms_median = 0;
    };
    std::vector<Total> tot(kinds);
    std::vector<std::vector<std::vector<std::uint32_t>>> where(g_bench.subs.size(), std::vector<std::vector<std::uint32_t>>(kinds));  // [submit][class] -> word offset of each shape's record
    std::uint64_t runs = 0, hw_runs = 0, shapes = 0;
    double area_all = 0;
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        const BenchSubmit &sub = g_bench.subs[i];
        std::size_t info = 0;
        for (std::size_t n = 0; n < sub.commands.size(); ++n) {
            const Command &c = sub.commands[n];
            if (c.pipeline != kRaster) continue;
            while (info < sub.info.size() && sub.info[info].index < n) ++info;
            if (info >= sub.info.size() || sub.info[info].index != n) continue;
            const BenchInfo &bi = sub.info[info];
            const std::uint32_t *param = sub.params.data() + static_cast<std::size_t>(c.param) * (kParamStride / 4);
            const std::uint32_t prim_offset = param[1], setup_offset = param[2];
            std::vector<bool> seen(kinds, false);
            int classes_in_run = 0;
            for (std::uint32_t j = 0; j < bi.prims; ++j) {
                const std::uint32_t at = prim_offset + j * kPrimWords;
                const std::uint32_t *rec = sub.arena.data() + at;
                const int k = hw::shape_class(rec, sub.arena.data() + setup_offset + rec[0] * kSetupWords);
                const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
                const double area = (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
                ++tot[k].shapes;
                tot[k].area += area;
                area_all += area;
                ++shapes;
                where[i][k].push_back(at);
                if (!seen[k]) {
                    seen[k] = true;
                    ++tot[k].runs;
                    ++classes_in_run;
                }
            }
            ++runs;
            bool all_hw = true;
            for (int k = 0; k < kinds; ++k) all_hw = all_hw && (!seen[k] || hw::class_is_hardware(k));
            if (all_hw) ++hw_runs;
            if (classes_in_run == 1)
                for (int k = 0; k < kinds; ++k)
                    if (seen[k]) ++tot[k].only;
        }
    }
    const auto timed = [&](double &median) {
        std::vector<double> t;
        for (int trial = 0; trial < 5; ++trial) t.push_back(bench_time(bufs, 0, reps, true));
        std::sort(t.begin(), t.end());
        median = t[t.size() / 2];
        return t.front();
    };
    const auto upload = [&](std::size_t i, const std::vector<std::uint32_t> &arena) {
        if (!arena.empty()) wgpuQueueWriteBuffer(g_queue, bufs[i].data, 0, arena.data(), arena.size() * 4);
    };
    const auto hide = [&](std::vector<std::vector<std::uint32_t>> &copies, std::size_t i, const std::vector<std::uint32_t> &offsets) {
        for (std::uint32_t at : offsets) copies[i][at + 2] = 0x7FFF7FFFu, copies[i][at + 3] = 0;  // the box test of the drawing program fails everywhere
    };
    double base_median = 0;
    bench_time(bufs, 0, 3, true);
    const double base = timed(base_median);
    std::fprintf(stderr, "[class] the unchanged frame: best %.3f ms, median %.3f ms per frame (5 trials of %u replays)\n", base, base_median, reps);
    std::vector<std::vector<std::uint32_t>> copies;
    for (const BenchSubmit &sub : g_bench.subs) copies.push_back(sub.arena);
    const auto run_without = [&](const std::vector<int> &which, double &median) {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copies[i] = g_bench.subs[i].arena;
            for (int k : which) hide(copies, i, where[i][k]);
            upload(i, copies[i]);
        }
        wait_gpu();
        const double best = timed(median);
        for (std::size_t i = 0; i < copies.size(); ++i) upload(i, g_bench.subs[i].arena);
        wait_gpu();
        return best;
    };
    {  // control: the arena uploaded again with nothing hidden must time like the unchanged frame, or the differences below are an artefact of the upload
        double median = 0;
        const double control = run_without({}, median);
        std::fprintf(stderr, "[class] control (arena uploaded again, nothing hidden): best %.3f / median %.3f ms\n", control, median);
    }
    for (int k = 0; k < kinds; ++k) {
        if (!tot[k].shapes) continue;
        double median = 0;
        const double without = run_without({k}, median);
        tot[k].ms = base - without;
        tot[k].ms_median = base_median - median;
    }
    std::vector<int> tricky, friendly;
    for (int k = 0; k < kinds; ++k)
        if (tot[k].shapes) (hw::class_is_hardware(k) ? friendly : tricky).push_back(k);
    double only_hw = 0, only_hw_median = 0, only_tricky = 0, only_tricky_median = 0;
    if (!tricky.empty()) only_hw = run_without(tricky, only_hw_median);
    if (!friendly.empty()) only_tricky = run_without(friendly, only_tricky_median);
    std::fprintf(stderr, "[class] %zu drawing runs, %llu shapes, %.0f covered pixels (before the depth test); runs with only card-friendly shapes: %llu (%.1f%%)\n", static_cast<std::size_t>(runs), static_cast<unsigned long long>(shapes), area_all, static_cast<unsigned long long>(hw_runs),
                 100.0 * static_cast<double>(hw_runs) / static_cast<double>(std::max<std::uint64_t>(1, runs)));
    for (int k = 0; k < kinds; ++k) {
        if (!tot[k].shapes) continue;
        std::fprintf(stderr, "[class] %-62s runs %4llu (only this: %4llu) shapes %6llu (%5.1f%%) pixels %10.0f (%5.1f%%) chip ms %6.3f best / %6.3f median\n", hw::class_name(k), static_cast<unsigned long long>(tot[k].runs), static_cast<unsigned long long>(tot[k].only),
                     static_cast<unsigned long long>(tot[k].shapes), 100.0 * static_cast<double>(tot[k].shapes) / static_cast<double>(std::max<std::uint64_t>(1, shapes)), tot[k].area, 100.0 * tot[k].area / std::max(1.0, area_all), tot[k].ms, tot[k].ms_median);
    }
    std::fprintf(stderr, "[class] compute path, only the card-friendly shapes (the rest hidden): best %.3f / median %.3f ms; only the other shapes: best %.3f / median %.3f ms; the frame: best %.3f / median %.3f ms\n", only_hw, only_hw_median, only_tricky, only_tricky_median, base, base_median);
}

// The card path's replay of the captured frame; `vram` is the memory after the painter's replay of the same frame.
void bench_card(const std::vector<std::uint32_t> &vram, std::vector<BenchBuffers> &bufs, unsigned reps, void (*shot)(const char *)) {
    hw::Context ctx{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_cache, g_layout, {}, kUpload, kLoadClut, kRaster, kDecode, kSnapshot, g_scale, g_bench.vram_copy, bytes_of_vram(), kGsShader};
    ctx.pipelines.assign(g_pipelines, g_pipelines + kPipelines);
    ctx.read_vram = [](std::vector<std::uint32_t> &out) {
        out.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_vram, out.size() * 4, out.data());
    };
    ctx.read_before = [](std::vector<std::uint32_t> &out) {
        out.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_bench.vram_copy, out.size() * 4, out.data());
    };
    ctx.painter_vram = &vram;
    std::vector<hw::Sub> subs;
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        hw::Sub sub;
        for (const Command &c : g_bench.subs[i].commands) sub.commands.push_back({static_cast<std::uint32_t>(c.pipeline), c.x, c.y, c.param});
        sub.group = bufs[i].group;
        subs.push_back(std::move(sub));
    }
    hw::run(ctx, subs, reps, [] { wait_gpu(); }, shot);
}

void bench_run() {
    g_bench.capturing = false;
    g_bench.done = true;
    // a window repeats the last picture in vblanks without new drawing: those submits carry no commands, or only the one that shows
    // the picture (VCKing's Steam Deck log, 21/12: vblank 9000 had "display 1" alone, and the bench timed nothing but its own overhead)
    if (std::all_of(g_bench.subs.begin(), g_bench.subs.end(), [](const BenchSubmit &b) {
            return std::all_of(b.commands.begin(), b.commands.end(), [](const Command &c) { return c.pipeline == kDisplay; });
        })) {
        std::fprintf(stderr, "[bench] no drawing in that frame (the picture shown again): the next one\n");
        if (hw::enabled() && hw::diff_enabled()) {  // arm for the next frame
            if (g_bench.vram_copy) wgpuBufferRelease(g_bench.vram_copy);
            g_bench.vram_copy = nullptr;
            g_bench.done = false;
            g_bench.vblank = g_vblanks + 2;
        } else if (g_bench.tries++ < 8) {  // capture the very next vblank instead (a game at 25 fps draws in every other one)
            if (g_bench.vram_copy) wgpuBufferRelease(g_bench.vram_copy);
            g_bench.vram_copy = nullptr;
            g_bench.done = false;
            g_bench.vblank = g_vblanks + 1;
            bench_start();
        }
        return;
    }
    wait_gpu();
    std::vector<BenchBuffers> bufs;
    std::size_t total_commands = 0;
    std::uint64_t kind_count[kPipelines] = {};
    for (const BenchSubmit &sub : g_bench.subs) {
        BenchBuffers b;
        b.params = make_buffer(std::max<std::uint64_t>(sub.params.size() * 4, kParamStride), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        b.data = make_buffer(std::max<std::uint64_t>(sub.arena.size() * 4, 16), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        if (!sub.params.empty()) wgpuQueueWriteBuffer(g_queue, b.params, 0, sub.params.data(), sub.params.size() * 4);
        if (!sub.arena.empty()) wgpuQueueWriteBuffer(g_queue, b.data, 0, sub.arena.data(), sub.arena.size() * 4);
        b.group = make_group(b.params, b.data);
        bufs.push_back(b);
        total_commands += sub.commands.size();
        for (const Command &c : sub.commands) ++kind_count[c.pipeline];
    }
    wait_gpu();
    if (hw::enabled() && hw::diff_enabled()) {  // tests/hwalpha.cpp: the painter once, the card path once, then arm the bench for the next frame
        bench_time(bufs, 0, 1, true);
        std::vector<std::uint32_t> painter(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_vram, painter.size() * 4, painter.data());
        bench_card(painter, bufs, 1, nullptr);
        for (BenchBuffers &b : bufs) {
            wgpuBindGroupRelease(b.group);
            wgpuBufferRelease(b.params);
            wgpuBufferRelease(b.data);
        }
        wgpuBufferRelease(g_bench.vram_copy);
        g_bench.vram_copy = nullptr;
        g_bench.done = false;
        g_bench.vblank = g_vblanks + 2;
        return;
    }
    std::fprintf(stderr, "[bench] %zu submits, %zu commands:", g_bench.subs.size(), total_commands);
    for (int k = 0; k < kPipelines; ++k) std::fprintf(stderr, " %s %llu", kEntryPoints[k], static_cast<unsigned long long>(kind_count[k]));
    std::fprintf(stderr, "\n");
    const unsigned reps = static_cast<unsigned>(g_bench.reps);
    const unsigned all = (1u << kPipelines) - 1;
    struct Variant {
        const char *name;
        unsigned skip;
        bool restore;
        int size_filter = 0;
    };
    g_bench_glow.assign(g_bench.subs.size(), {});
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        g_bench_glow[i].assign(g_bench.subs[i].commands.size(), 0);
        for (const BenchInfo &b : g_bench.subs[i].info)
            if (b.index < g_bench_glow[i].size() && b.prims && b.kinds[1] == b.prims && b.tiles >= 400) g_bench_glow[i][b.index] = 1;
    }
    const Variant variants[] = {{"restore only", all, true},
                                {"everything", 0, true},
                                {"without raster", 1u << kRaster, true},
                                {"without decode", 1u << kDecode, true},
                                {"without snapshot", 1u << kSnapshot, true},
                                {"without decode and snapshot", (1u << kDecode) | (1u << kSnapshot), true},
                                {"without raster and snapshot", (1u << kRaster) | (1u << kSnapshot), true},
                                {"raster only", all & ~(1u << kRaster), true},
                                {"snapshot only", all & ~(1u << kSnapshot), true},
                                {"decode only", all & ~(1u << kDecode), true},
                                {"upload and clut only", all & ~((1u << kUpload) | (1u << kLoadClut)), true},
                                {"upload only", all & ~(1u << kUpload), true},
                                {"clut only", all & ~(1u << kLoadClut), true},
                                {"copy and display only", all & ~((1u << kCopyRead) | (1u << kCopyWrite) | (1u << kDisplay)), true},
                                {"raster, big runs only (over 8 tiles)", all & ~(1u << kRaster), true, 1},
                                {"raster, small runs only (8 tiles or fewer)", all & ~(1u << kRaster), true, 2},
                                {"everything but the sprite-only runs", 0, true, 3},
                                {"everything but the sprite-only runs, raster only", all & ~(1u << kRaster), true, 3},
                                {"raster, sprite-only runs (glow) only", all & ~(1u << kRaster), true, 4}};
    bench_time(bufs, 0, 3, true);  // warm up
    for (const Variant &v : variants) {
        double best = 1e30;
        for (int trial = 0; trial < 3; ++trial) best = std::min(best, bench_time(bufs, v.skip, reps, v.restore, v.size_filter));
        std::fprintf(stderr, "[bench] %-32s %8.3f ms per frame\n", v.name, best);
    }
    if (hw::class_enabled()) bench_classes(bufs, reps);
    // what one dispatch costs when it does next to nothing: 64 words copied by a snapshot
    {
        BenchBuffers micro;
        micro.params = make_buffer(kParamStride, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        micro.data = make_buffer(16, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        const std::uint32_t record[kParamStride / 4] = {0, 64};
        wgpuQueueWriteBuffer(g_queue, micro.params, 0, record, sizeof record);
        micro.group = make_group(micro.params, micro.data);
        const Command tiny{kSnapshot, 1, 1, 0};
        double best = 1e30;
        for (int trial = 0; trial < 5; ++trial) best = std::min(best, bench_one(micro, tiny, 400));
        std::fprintf(stderr, "[bench] tiny dispatch: %.2f us each (400 in a row)\n", best * 1000.0 / 400.0);
        const double one = bench_one(micro, tiny, 1);
        std::fprintf(stderr, "[bench] submit and wait for one tiny dispatch: %.0f us\n", one * 1000.0);
        // per drawing run: the same run 8 times in a row, minus the same number of tiny dispatches
        const unsigned count = 8;
        double base = 1e30;
        for (int trial = 0; trial < 5; ++trial) base = std::min(base, bench_one(micro, tiny, count));
        if (os::env("PS2_GPU_BENCH_DETAIL") != "0")
            for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
                std::size_t info = 0;
                for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                    const Command &c = g_bench.subs[i].commands[n];
                    if (c.pipeline != kRaster && c.pipeline != kSnapshot) continue;
                    double t = 1e30;
                    for (int trial = 0; trial < 3; ++trial) t = std::min(t, bench_one(bufs[i], c, count));
                    const double us = std::max(0.0, t - base) * 1000.0 / count;
                    if (c.pipeline == kSnapshot) {
                        std::fprintf(stderr, "[bench-run] %zu.%zu snapshot groups %u us %.1f\n", i, n, c.x * c.y, us);
                        continue;
                    }
                    while (info < g_bench.subs[i].info.size() && g_bench.subs[i].info[info].index < n) ++info;
                    if (info >= g_bench.subs[i].info.size() || g_bench.subs[i].info[info].index != n) continue;
                    const BenchInfo &b = g_bench.subs[i].info[info];
                    std::fprintf(stderr,
                                 "[bench-run] %zu.%zu raster us %.1f version %03X%s tiles %u prims %u entries %u snapshot %u tri %u sprite %u line %u point %u tex %u blend %u ztest %u zwrite %u atest %u bilinear %u fog %u date %u fpsm %u tpsm %u setups %u area %.0f bbox %.0f\n",
                                 i, n, us, static_cast<unsigned>(c.variant), c.mip ? "m" : c.strips ? "s" : "", b.tiles, b.prims, b.entries, b.snapshot, b.kinds[0], b.kinds[1], b.kinds[2], b.kinds[3], b.textured, b.blended, b.ztest, b.zwrite,
                                 b.atest, b.bilinear, b.fog, b.date, b.fpsm, b.tpsm, b.setups, b.area, b.bbox);
                }
            }
        wgpuBindGroupRelease(micro.group);
        wgpuBufferRelease(micro.params);
        wgpuBufferRelease(micro.data);
    }
    // the memory after one more copy of the frame: a fingerprint to compare builds (and the whole memory in a file if asked for)
    bench_time(bufs, 0, 1, true);
    if (hw::enabled()) bench_shot("compute");
    std::vector<std::uint32_t> vram(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    std::fprintf(stderr, "[bench] memory after the frame: hash %016llx\n", static_cast<unsigned long long>(fnv_hash(vram, 0, vram.size())));
    if (const std::string path = os::env("PS2_GPU_BENCH_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "wb")) {
            std::fwrite(vram.data(), 4, vram.size(), f);
            std::fclose(f);
        }
    }
    if (hw::enabled()) {
        hw::survey_print();
        bench_card(vram, bufs, reps, bench_shot);
    }
    for (BenchBuffers &b : bufs) {
        wgpuBindGroupRelease(b.group);
        wgpuBufferRelease(b.params);
        wgpuBufferRelease(b.data);
    }
}

// The highest mip level the mipmap words `mip` (make_mip) let a pixel read: 0 when only the base texture is read. With LCM = 1 the level of
// detail is K alone, so at most the level after floor(K) is reached (the *_MIPMAP_LINEAR blend); K <= 0 magnifies (level 0).
std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = (mip[0] >> 1) & 7u, mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const float lod = static_cast<float>(static_cast<std::int32_t>(((mip[0] >> 16) & 0xFFFu) << 20) >> 20) / 16.0f;
        if (lod <= 0.0f) return 0;
        return std::min(static_cast<std::uint32_t>(std::floor(lod)) + 1u, mxl);
    }
    return mxl;
}

// The shader's picture of a memory format: base address, pages per row, swizzle table, packed layout bits, pixel mask (what fmt_of in gs.wgsl used to compute per tile pass).
void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {
    constexpr std::uint32_t kOff32 = 0, kOffZ32 = 2048, kOff16 = 4096, kOff16S = 8192, kOffZ16 = 12288, kOffZ16S = 16384, kOff8 = 20480, kOff4 = 28672;
    std::uint32_t pws = 6, phs = 5, table = kOff32, amask = 0, nbit = 0, fixed = 0, mask = 0xFFFFFFFFu;
    switch (psm) {
    case 0x30: table = kOffZ32; break;
    case 0x31: table = kOffZ32; mask = 0xFFFFFFu; break;
    case 0x01: mask = 0xFFFFFFu; break;
    case 0x02: phs = 6; table = kOff16; amask = 2; mask = 0xFFFFu; break;
    case 0x0A: phs = 6; table = kOff16S; amask = 2; mask = 0xFFFFu; break;
    case 0x32: phs = 6; table = kOffZ16; amask = 2; mask = 0xFFFFu; break;
    case 0x3A: phs = 6; table = kOffZ16S; amask = 2; mask = 0xFFFFu; break;
    case 0x13: pws = 7; phs = 6; table = kOff8; amask = 3; mask = 0xFFu; break;
    case 0x14: pws = 7; phs = 7; table = kOff4; amask = 3; nbit = 1; mask = 0xFu; break;
    case 0x1B: fixed = 24; mask = 0xFFu; break;
    case 0x24: fixed = 24; mask = 0xFu; break;
    case 0x2C: fixed = 28; mask = 0xFu; break;
    default: break;
    }
    out[0] = bp * 256u;
    out[1] = std::max(1u, (bw * 64u) >> pws);
    out[2] = table;
    out[3] = pws | (phs << 4) | (amask << 8) | (nbit << 10) | (fixed << 11);
    out[4] = mask;
}

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {
    const Context &c = st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    w[0] = flags;
    w[1] = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    w[2] = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    w[3] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[4] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    w[6] = zpsm;
    w[7] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[8] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[9] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    w[10] = (static_cast<std::uint32_t>(c.scissor) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 16) & 0x7FFu) << 16);
    w[11] = (static_cast<std::uint32_t>(c.scissor >> 32) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 48) & 0x7FFu) << 16);
    w[12] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    w[13] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    w[14] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[15] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[16] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[17] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[18] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[19] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[20] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[21] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = g_clut_slot;
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    fmt_words(w[14], w[12], w[13], w + 25);
    fmt_words(w[3], w[1], w[2], w + 30);
    fmt_words(w[6], w[5], w[2], w + 35);
    return flags;
}

// The mipmap words of a setup (docs/mipmap.md), kept out of the 40 setup words: [0] is 0 when the texture
// is sampled as before (one level and the same filter for magnification and reduction), else bit 31 plus TEX1's LCM (bit 0), MXL (bits 1-3,
// at most 6), MMAG (4), MMIN (5-7), L (8-9) and K (16-27, signed 7.4); [1..6] base pointer | buffer width << 14 of levels 1 to 6 (mip_levels).
// Returns the highest level a pixel can read: 0 when only the base texture is read.
std::uint32_t make_mip(const State &st, std::uint64_t attr, std::uint32_t *m) {
    std::fill(m, m + kMipWords, 0u);
    static const bool off = std::getenv("PS2_MIPMAP") && std::getenv("PS2_MIPMAP")[0] == '0';  // PS2_MIPMAP=0: level 0 and MMAG's filter, as before (an A/B aid)
    if (!(attr & 0x10u) || off) return 0;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u), mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    const std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u, l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u, kraw = static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    std::uint32_t bp[7], bw[7];
    mip_levels(c, bp, bw);
    for (int n = 1; n <= 6; ++n) m[n] = bp[n] | (bw[n] << 14);
    return mip_top_of(m);
}

// Whether a shape of a setup with mipmap words draws exactly as it would with none (23/12): every pixel of it picks level 0 with MMAG's
// filter (gs.wgsl mip_pick: LOD <= 0), and nothing else in the draw program looks at the words (mip_levels is false: no levels, or LCM = 1
// with K <= 0). Its setup then goes without them (level 0 and MMAG's filter, as make_mip leaves a setup whose filters are the same), and a
// batch with no other setup that has them runs the program without the mipmap code: Final Fantasy X's boss "X" (~1 900 lines that only
// pick the filter) 35.0 -> 30.3 ms a picture on the AMD chip inside a Ryzen at 2x, with the same memory after the frame. LOD is K with
// LCM = 1 (worked out the same way as the shader: exact), else log2(1 / |q|) << L + K, with q = 1 for UV coordinates and else the
// vertices' Q blended between them: held at -1/32 or less for the smallest |Q| of the vertices (all of one sign), well clear of the
// rounding of log2 and of the blend. PS2_MIP_TRIM=0 keeps the words on every shape (an A/B aid).
bool mip_unused(const std::uint32_t *mip, const Vertex *v, int count, bool fst) {
    static const bool off = std::getenv("PS2_MIP_TRIM") && std::getenv("PS2_MIP_TRIM")[0] == '0';
    const std::uint32_t m = mip[0];
    if (!m || off) return false;
    const double k = static_cast<double>(static_cast<std::int32_t>(((m >> 16) & 0xFFFu) << 20) >> 20) / 16.0;
    if (m & 1u) return k <= 0.0;
    const std::uint32_t mxl = (m >> 1) & 7u, mmin = (m >> 5) & 7u;
    if (mxl != 0 && mmin >= 2) return false;  // levels: mip_levels is true, and the program draws such shapes other ways too (cells, point reads)
    double qmin = 1.0;
    if (!fst) {
        if (count < 1) return false;
        const bool positive = v[0].q > 0.0f;
        qmin = 1e300;
        for (int i = 0; i < count; ++i) {
            const float q = v[i].q;
            if (!std::isfinite(q) || q == 0.0f || (q > 0.0f) != positive) return false;
            qmin = std::min(qmin, std::fabs(static_cast<double>(q)));
        }
    }
    const double l = static_cast<double>(1u << ((m >> 8) & 3u));
    return std::log2(1.0 / qmin) * l + k <= -1.0 / 32.0;
}

// The bytes the mip levels 1 to `top` of a setup span (the base texture is cache.tex, the region of setup words 12 to 14).
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top) {
    Range r;
    const std::uint32_t tw = setup[15] & 0xFFu, th = setup[15] >> 8;
    for (std::uint32_t n = 1; n <= top; ++n) {
        const std::uint32_t lw = tw > n ? tw - n : 0u, lh = th > n ? th - n : 0u;
        const int w = std::max(1 << lw, static_cast<int>((setup[18] >> 16) >> n) + 1), h = std::max(1 << lh, static_cast<int>((setup[19] >> 16) >> n) + 1);
        const Range level = region(mip[n] & 0x3FFFu, (mip[n] >> 14) & 0x3Fu, setup[14], 0, 0, w - 1, h - 1);
        r.add(level.lo, level.hi);
    }
    return r;
}

// The smallest and largest texel position (u0, v0, u1, v1, in texels, before any wrap mode) that the corners of a shape name; false when they cannot be said.
bool texel_extent(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, float &u0, float &v0, float &u1, float &v1) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    u0 = v0 = 1e30f;
    u1 = v1 = -1e30f;
    for (int i = 0; i < count; ++i) {
        float u, t;
        if (fst) {
            u = static_cast<float>(v[i].u) / 16.0f;
            t = static_cast<float>(v[i].v) / 16.0f;
        } else {
            const float q = prim == 6 ? v[count - 1].q : v[i].q;
            if (!(q > 0.0f) || !(v[0].q > 0.0f) || !(v[count - 1].q > 0.0f)) return false;
            u = v[i].s / q * static_cast<float>(tw);
            t = v[i].t / q * static_cast<float>(th);
        }
        if (!std::isfinite(u) || !std::isfinite(t)) return false;
        u0 = std::min(u0, u);
        u1 = std::max(u1, u);
        v0 = std::min(v0, t);
        v1 = std::max(v1, t);
    }
    return true;
}

bool texel_rect(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, int rect[4]) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    float u0, v0, u1, v1;
    if (!texel_extent(setup, v, count, prim, fst, u0, v0, u1, v1)) return false;
    const auto axis = [](std::uint32_t mode, float lo, float hi, int size, std::uint32_t clamp, int &a, int &b) {
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::ceil(hi)) + 1;
        switch (mode) {
        case 0:
            if (a < 0 || b >= size) {
                a = 0;
                b = size - 1;
            }
            return true;
        case 1:
            a = std::clamp(a, 0, size - 1);
            b = std::clamp(b, 0, size - 1);
            return true;
        case 2: {
            const int minv = static_cast<int>(clamp & 0x3FFu), maxv = static_cast<int>(clamp >> 16);
            a = std::clamp(a, minv, std::max(minv, maxv));
            b = std::clamp(b, minv, std::max(minv, maxv));
            return true;
        }
        default: return false;
        }
    };
    int ua, ub, va, vb;
    if (!axis((setup[7] >> 24) & 3u, u0, u1, tw, setup[18], ua, ub) || !axis((setup[7] >> 26) & 3u, v0, v1, th, setup[19], va, vb)) return false;
    rect[0] = std::max(ua, 0);
    rect[1] = std::max(va, 0);
    rect[2] = std::max(ub, 0);
    rect[3] = std::max(vb, 0);
    return true;
}

bool shares_frame(const std::uint32_t *setup, const Batch &b) {
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    return setup[12] == b.fbp && setup[13] == b.fbw && (setup[14] == b.fpsm || (wide(setup[14]) && wide(b.fpsm)));
}

bool drawn_under(const Batch &b, const int rect[4]) {
    const auto hits = [&](int x0, int y0, int x1, int y1) { return rect[0] <= x1 && x0 <= rect[2] && rect[1] <= y1 && y0 <= rect[3]; };
    const std::size_t prims = b.prims.size() / kPrimWords;
    if (prims > 64) return hits(b.minx, b.miny, b.maxx, b.maxy);
    for (std::size_t i = 0; i < prims; ++i) {
        const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
        if (hits(static_cast<int>(lo & 0xFFFFu), static_cast<int>(lo >> 16), static_cast<int>(hi & 0xFFFFu), static_cast<int>(hi >> 16))) return true;
    }
    return false;
}

// PS2_EXACT_SELFTEST=1 (any program will do, no disc: docs/mgs3.md, "Checking the word sets"): runs sprite_taps and exact_clear on random sprites in 32-bit colour against a
// look at every pixel, the way the draw program samples (the float arithmetic of shade_at with and without a fused multiply-add, every sub-sample of the pixel, every tap of
// the bilinear filter, the wrap modes) and the addresses of ps2::gs::address32, which this code does not share. A sprite that the word sets let join although a pixel reads a word
// an earlier sprite of the batch wrote, or a tap outside the range sprite_taps gives, is a failure; a sprite kept out without a shared word is only counted.
void exact_selftest() {
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto rnd = [&seed](std::uint32_t n) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::uint32_t>((seed >> 11) % n);
    };
    const std::uint32_t saved_scale = g_scale;
    int failures = 0, sprites = 0, joined = 0, kept_out = 0, false_alarms = 0;
    for (int round = 0; round < 6000; ++round) {
        g_scale = 1 + rnd(3);
        reset_batch();
        std::uint32_t setup[kSetupWords] = {};
        const std::uint32_t tw = 5 + rnd(4), th = 5 + rnd(4), wms = rnd(4), wmt = rnd(4);
        const bool bilinear = rnd(2) != 0;
        setup[0] = 2u | 16u | (bilinear ? 16384u : 0u);
        setup[1] = 32u * rnd(3);
        setup[2] = 1u << (1 + rnd(3));
        setup[3] = PSMCT32;
        setup[7] = (wms << 24) | (wmt << 26);
        setup[12] = setup[1] + 32u * rnd(4);
        setup[13] = 1u << rnd(4);
        setup[14] = PSMCT32;
        setup[15] = tw | (th << 8);
        const auto bounds = [&](std::uint32_t mode, std::uint32_t bits, std::uint32_t &lo, std::uint32_t &hi) {
            const std::uint32_t size = 1u << bits;
            if (mode == 2) {
                lo = rnd(size / 2);
                hi = lo + rnd(size / 2);
            } else {
                lo = rnd(size);
                hi = rnd(size);
            }
        };
        std::uint32_t minu, maxu, minv, maxv;
        bounds(wms, tw, minu, maxu);
        bounds(wmt, th, minv, maxv);
        setup[18] = minu | (maxu << 16);
        setup[19] = minv | (maxv << 16);
        fmt_words(setup[14], setup[12], setup[13], setup + 25);
        fmt_words(setup[3], setup[1], setup[2], setup + 30);
        Batch &b = g_batch;
        b.setups.assign(setup, setup + kSetupWords);
        std::vector<std::uint32_t> written;
        const auto wrap = [&](std::uint32_t mode, int t, int size, std::uint32_t lo, std::uint32_t hi) {
            switch (mode) {
            case 0: return t & (size - 1);
            case 1: return std::clamp(t, 0, size - 1);
            case 2: return std::clamp(t, static_cast<int>(lo), static_cast<int>(hi));
            default: return static_cast<int>((static_cast<std::uint32_t>(t) & lo) | hi);
            }
        };
        const int count = 2 + static_cast<int>(rnd(6));
        for (int n = 0; n < count; ++n) {
            const int w = 1 + static_cast<int>(rnd(12)), h = 1 + static_cast<int>(rnd(6));
            const float x0 = static_cast<float>(rnd(100)) + 0.25f * static_cast<float>(rnd(4)), y0 = static_cast<float>(rnd(50)) + 0.25f * static_cast<float>(rnd(4));
            const float ratios[] = {1.0f, 1.0f, 2.0f, 0.5f, 1.5f, 0.75f, 3.0f};
            const float rw = ratios[rnd(7)], rh = ratios[rnd(7)];
            const float u0 = static_cast<float>(rnd((1u << tw) * 16u)) + (rnd(2) ? 8.0f : 0.0f), v0 = static_cast<float>(rnd((1u << th) * 16u)) + (rnd(2) ? 8.0f : 0.0f);
            const float u1 = u0 + std::floor(static_cast<float>(w) * rw * 16.0f), v1 = v0 + std::floor(static_cast<float>(h) * rh * 16.0f);
            const int minx = static_cast<int>(std::ceil(x0)), miny = static_cast<int>(std::ceil(y0)), maxx = static_cast<int>(std::ceil(x0 + static_cast<float>(w))) - 1, maxy = static_cast<int>(std::ceil(y0 + static_cast<float>(h))) - 1;
            if (minx > maxx || miny > maxy) continue;
            std::uint32_t rec[kPrimWords] = {};
            const float geometry[4] = {x0, y0, static_cast<float>(w), static_cast<float>(h)}, uv[6] = {u0, v0, 1.0f, u1, v1, 1.0f};
            rec[1] = 1;
            std::memcpy(rec + 4, geometry, sizeof geometry);
            std::memcpy(rec + 15, uv, sizeof uv);
            // what the draw program reads: floats as in shade_at, every sub-sample position and the whole position of the pixel (the nearest read of a sprite that is not scaled)
            std::vector<int> us[2];
            int actual_lo[2] = {1 << 30, 1 << 30}, actual_hi[2] = {-(1 << 30), -(1 << 30)};
            for (int axis = 0; axis < 2; ++axis) {
                const float origin = geometry[axis], d = geometry[2 + axis], a = uv[axis], bb = uv[3 + axis];
                for (int p = axis ? miny : minx; p <= (axis ? maxy : maxx); ++p)
                    for (std::uint32_t j = 0; j <= g_scale; ++j) {
                        const float centre = g_scale > 1 ? 0.5f / static_cast<float>(g_scale) - 0.5f : 0.0f;
                        const float position = j == g_scale ? static_cast<float>(p) : static_cast<float>(p) + static_cast<float>(j) / static_cast<float>(g_scale) + centre;
                        const float t = d != 0.0f ? (position - origin) / d : 0.0f;
                        for (const bool fused : {false, true}) {
                            const float u = (fused ? std::fma(bb - a, t, a) : a + (bb - a) * t) / 16.0f;
                            const int first = static_cast<int>(std::floor(bilinear ? u - 0.5f : u));
                            for (const int tap : {first, first + (bilinear ? 1 : 0)}) {
                                us[axis].push_back(tap);
                                actual_lo[axis] = std::min(actual_lo[axis], tap);
                                actual_hi[axis] = std::max(actual_hi[axis], tap);
                            }
                        }
                    }
            }
            int lo[2], hi[2];
            if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi)) {
                ++failures;
                std::fprintf(stderr, "[exact-selftest] FAIL: sprite_taps gives nothing for a textured sprite\n");
                continue;
            }
            for (int axis = 0; axis < 2; ++axis)
                if (actual_lo[axis] < lo[axis] || actual_hi[axis] > hi[axis]) {
                    ++failures;
                    std::fprintf(stderr, "[exact-selftest] FAIL: axis %d reads %d..%d, sprite_taps says %d..%d (scale %u, bilinear %d, d %g, u %g..%g)\n", axis, actual_lo[axis], actual_hi[axis], lo[axis], hi[axis], g_scale, bilinear, geometry[2 + axis], uv[axis], uv[3 + axis]);
                }
            std::vector<std::uint32_t> reads;
            for (const int v : us[1])
                for (const int u : us[0])
                    reads.push_back(address32(setup[12], setup[13], static_cast<std::uint32_t>(wrap(wms, u, 1 << tw, minu, maxu)), static_cast<std::uint32_t>(wrap(wmt, v, 1 << th, minv, maxv))) / 4);
            bool hazard = false;
            for (const std::uint32_t word : reads) hazard = hazard || std::find(written.begin(), written.end(), word) != written.end();
            ++sprites;
            if (!b.prims.empty()) {
                Range span;
                if (exact_clear(rec, setup, minx, miny, maxx, maxy, span)) {
                    ++joined;
                    if (hazard) {
                        ++failures;
                        std::fprintf(stderr, "[exact-selftest] FAIL: a sprite joined the batch although it reads a word an earlier sprite writes (round %d)\n", round);
                    }
                } else {
                    ++kept_out;
                    if (!hazard) ++false_alarms;
                    reset_batch();
                    b.setups.assign(setup, setup + kSetupWords);
                    written.clear();
                }
            }
            rec[0] = 0;
            rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
            rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
            b.prims.append(rec, kPrimWords);
            exact_follow(rec, setup);
            for (int y = miny; y <= maxy; ++y)
                for (int x = minx; x <= maxx; ++x) written.push_back(address32(setup[1], setup[2], static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) / 4);
        }
    }
    reset_batch();
    g_scale = saved_scale;
    std::fprintf(stderr, "[exact-selftest] %s: %d sprites asked about, %d joined, %d kept out (%d of them with no shared word), %d failures\n", failures ? "FAIL" : "PASS", sprites, joined, kept_out, false_alarms, failures);
}

void attrs(std::uint32_t *rec, int n, const Vertex &v, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    rec[12 + n] = c.r | (static_cast<std::uint32_t>(c.g) << 8) | (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
    rec[15 + n * 3] = f2u(fst ? static_cast<float>(v.u) : v.s);
    rec[16 + n * 3] = f2u(fst ? static_cast<float>(v.v) : v.t);
    rec[17 + n * 3] = f2u(fst ? 1.0f : v.q);
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

}

Mode g_current_mode = Mode::off;

#ifdef _WIN32
extern "C" unsigned long __stdcall GetModuleFileNameW(void *module, wchar_t *name, unsigned long size);
#endif

// The full path of dxcompiler.dll when it and dxil.dll sit next to the program (scripts/fetch_dxc.sh, copied by CMake), else "".
// PS2_DX12_COMPILER=fxc leaves DXC out, =dxc says so when it cannot be used; unset: DXC when the two files are there.
static std::string find_dxc() {
#ifdef _WIN32
    const std::string want = [] {
        std::string v = os::env("PS2_DX12_COMPILER");
        for (char &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return v;
    }();
    if (!want.empty() && want != "fxc" && want != "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=%s is not fxc or dxc: ignored\n", want.c_str());
    if (want == "fxc") return {};
    wchar_t buf[1024] = {};
    const unsigned long n = GetModuleFileNameW(nullptr, buf, 1024);
    if (n == 0 || n >= 1024) return {};
    const std::filesystem::path dir = std::filesystem::path(std::wstring(buf, n)).parent_path();
    std::error_code ec;
    if (std::filesystem::exists(dir / "dxcompiler.dll", ec) && std::filesystem::exists(dir / "dxil.dll", ec)) return os::utf8(dir / "dxcompiler.dll");
    if (want == "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=dxc: dxcompiler.dll and dxil.dll are not next to the program (scripts/fetch_dxc.sh): DXC unavailable\n");
#endif
    return {};
}

static const char *g_dx12_compiler = nullptr;  // "DXC" or "FXC" once Direct3D 12 is open

// One try at starting a graphics API: an instance, an adapter and a device. On failure everything made is released again and false comes
// back, so the next API can be tried. A software adapter (Direct3D's WARP) is only taken when software_ok: a real graphics chip on
// another API is better.
// A graphics card's name for comparing (keys.ini 'gpu' against what the API calls it): letters and digits only, small, without (R) and (TM)
static std::string squash_name(const std::string &s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '(' && (s.compare(i, 3, "(R)") == 0 || s.compare(i, 3, "(r)") == 0)) { i += 2; continue; }
        if (s[i] == '(' && (s.compare(i, 4, "(TM)") == 0 || s.compare(i, 4, "(tm)") == 0)) { i += 3; continue; }
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    }
    return out;
}
// The card keys.ini names (the launcher took the name from DXGI; Vulkan and Direct3D 12 name the same card the same way, give or take (R))
static bool same_card(const std::string &api_name, const std::string &wanted) {
    const std::string a = squash_name(api_name), b = squash_name(wanted);
    return !a.empty() && !b.empty() && (a == b || a.find(b) != std::string::npos || b.find(a) != std::string::npos);
}

static bool open_backend([[maybe_unused]] std::uint32_t backends, const char *name, bool software_ok, [[maybe_unused]] const std::string &dxc_dll) {
#ifdef __EMSCRIPTEN__
    g_instance = wgpuCreateInstance(nullptr);
#else
    WGPUInstanceExtras extras = {};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = backends;
    // Direct3D 12 turns the WGSL into HLSL and compiles that: with Microsoft's DXC (dxcompiler.dll + dxil.dll) or, without it, with the
    // old FXC that comes with Windows. A non-empty dxc_dll is the full path of dxcompiler.dll (dxil.dll sits beside it).
    if (!dxc_dll.empty()) {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Dxc;
        extras.dxcPath = WGPUStringView{dxc_dll.data(), dxc_dll.size()};
    } else {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Fxc;
    }
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.nextInChain = &extras.chain;
    g_instance = wgpuCreateInstance(&id);
#endif
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] %s: no instance\n", name);
        return false;
    }
    WGPUAdapter adapter = nullptr;
    const auto give_up = [&] {
        if (g_device) wgpuDeviceRelease(g_device);
        if (adapter) wgpuAdapterRelease(adapter);
        wgpuInstanceRelease(g_instance);
        g_device = nullptr;
        g_instance = nullptr;
        return false;
    };
    bool adapter_done = false;
    // The graphics cards this API sees: the log lists them; keys.ini 'gpu' (the launcher's Advanced › Graphics card, PS2_GPU_NAME) picks one
    // by its name; else wgpu's high-performance choice, as always. A dedicated card left idle while the game got the chip inside the
    // processor (a laptop's Windows or NVIDIA setting) is told to the window (PS2_GPU_DEDICATED_IDLE: a note at the start, window.cpp).
    const std::string wanted = ps2::os::env("PS2_GPU_NAME");
    const bool pick = !wanted.empty() && squash_name(wanted) != "auto";
    std::string dedicated;
    WGPUAdapter dedicated_card = nullptr;  // the first dedicated card, for Automatic below (a reference held until then)
#ifndef __EMSCRIPTEN__
    {
        std::vector<WGPUAdapter> cards(wgpuInstanceEnumerateAdapters(g_instance, nullptr, nullptr));
        if (!cards.empty()) cards.resize(wgpuInstanceEnumerateAdapters(g_instance, nullptr, cards.data()));
        for (WGPUAdapter card : cards) {
            WGPUAdapterInfo ci = WGPU_ADAPTER_INFO_INIT;
            if (wgpuAdapterGetInfo(card, &ci) == WGPUStatus_Success) {
                const std::string cname(ci.device.data ? ci.device.data : "", ci.device.data ? ci.device.length : 0);
                const char *kind = ci.adapterType == WGPUAdapterType_DiscreteGPU ? "dedicated" : ci.adapterType == WGPUAdapterType_IntegratedGPU ? "inside the processor"
                                   : ci.adapterType == WGPUAdapterType_CPU ? "software" : "unknown kind";
                std::fprintf(stderr, "[gpu] %s card: %s (%s)\n", name, cname.c_str(), kind);
                if (ci.adapterType == WGPUAdapterType_DiscreteGPU && dedicated.empty()) {
                    dedicated = cname;
                    wgpuAdapterAddRef(card);
                    dedicated_card = card;
                }
                if (pick && !adapter && ci.adapterType != WGPUAdapterType_CPU && same_card(cname, wanted)) {
                    wgpuAdapterAddRef(card);
                    adapter = card;
                    adapter_done = true;
                    std::fprintf(stderr, "[gpu] the card chosen in keys.ini: %s\n", cname.c_str());
                }
                wgpuAdapterInfoFreeMembers(ci);
            }
            wgpuAdapterRelease(card);
        }
        if (pick && !adapter) std::fprintf(stderr, "[gpu] the card chosen in keys.ini (%s) is not among them: the fastest one instead\n", wanted.c_str());
    }
#endif
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference = std::getenv("PS2_GPU_LOW_POWER") ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
    options.forceFallbackAdapter = std::getenv("PS2_GPU_FALLBACK") != nullptr;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowSpontaneous;
    acb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter a, WGPUStringView, void *out, void *done) {
        if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
        *static_cast<bool *>(done) = true;
    };
    acb.userdata1 = &adapter;
    acb.userdata2 = &adapter_done;
    if (!adapter_done) wgpuInstanceRequestAdapter(g_instance, &options, acb);
    while (!adapter_done) pump();
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter for %s\n", name);
        if (dedicated_card) wgpuAdapterRelease(dedicated_card);
        return give_up();
    }
#ifdef _WIN32
    // Automatic on a PC with a dedicated card: the game takes that card even when it was given the graphics inside the processor (23/12:
    // a laptop's Windows Graphics setting or NVIDIA panel sends a game there; a GTX 1050 laptop crawled at 1x). A card chosen by name is
    // kept, as are the tests' PS2_GPU_LOW_POWER (PS2_GPU_IDLE_TEST=1 tries this with it); PS2_GPU_KEEP_GIVEN=1 keeps the card given (and
    // the note at the start, below). Only on Windows: a Linux laptop draws on its other card only through PRIME's own settings.
    if (dedicated_card && !pick && (!std::getenv("PS2_GPU_LOW_POWER") || std::getenv("PS2_GPU_IDLE_TEST")) && !std::getenv("PS2_GPU_KEEP_GIVEN")) {
        WGPUAdapterInfo gi = WGPU_ADAPTER_INFO_INIT;
        bool integrated = false;
        if (wgpuAdapterGetInfo(adapter, &gi) == WGPUStatus_Success) {
            integrated = gi.adapterType == WGPUAdapterType_IntegratedGPU;
            wgpuAdapterInfoFreeMembers(gi);
        }
        if (integrated) {
            std::fprintf(stderr, "[gpu] Automatic: the game was given the graphics inside the processor; it takes %s instead (PS2_GPU_KEEP_GIVEN=1 keeps the one given)\n",
                         dedicated.c_str());
            wgpuAdapterRelease(adapter);
            adapter = dedicated_card;
            dedicated_card = nullptr;
        }
    }
#endif
    if (dedicated_card) wgpuAdapterRelease(dedicated_card);
    bool selected_dx12 = false;
    g_vendor_id = g_device_id = 0;
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        selected_dx12 = info.backendType == WGPUBackendType_D3D12;
        g_vendor_id = info.vendorID;
        g_device_id = info.deviceID;
        g_adapter_name.assign(info.device.data ? info.device.data : "", info.device.data ? info.device.length : 0);
        const char *api = info.backendType == WGPUBackendType_Vulkan ? "Vulkan" : info.backendType == WGPUBackendType_D3D12 ? "Direct3D 12" : info.backendType == WGPUBackendType_Metal ? "Metal" : "other";
        const bool software = info.adapterType == WGPUAdapterType_CPU;
        if (software && !software_ok)
            std::fprintf(stderr, "[gpu] %s has only a software adapter (%.*s): looking for a real graphics chip on another API first\n", name, static_cast<int>(info.device.length), info.device.data);
        else
            std::fprintf(stderr, "[gpu] %.*s (%.*s) on %s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, api);
        // A graphics chip inside the processor (a laptop, a Steam Deck): the resolution chosen by the screen goes no higher than 2x
        // (window.cpp, auto_scale). The Deck at 3x took 25 to 33 ms a picture, at 2x about 20 (2026-12-16). A resolution the player
        // chose (keys.ini, the launcher, the quick menu) is kept.
        if (info.adapterType == WGPUAdapterType_IntegratedGPU) {
            ps2::os::set_env("PS2_GPU_INTEGRATED", "1");
            // given the chip inside the processor by the system though a dedicated card is there (not chosen by hand, not a test)
            // (PS2_GPU_IDLE_TEST=1, tests: the note with the chip inside the processor chosen by PS2_GPU_LOW_POWER)
            if (!dedicated.empty() && !pick && (!std::getenv("PS2_GPU_LOW_POWER") || std::getenv("PS2_GPU_IDLE_TEST"))) {
                std::fprintf(stderr, "[gpu] the game got the graphics inside the processor, though %s is here: Windows' Graphics settings or the "
                             "NVIDIA/AMD panel send it there; the launcher's Advanced > Graphics card chooses the card\n", dedicated.c_str());
                ps2::os::set_env("PS2_GPU_DEDICATED_IDLE", dedicated);
            }
            if (ps2::os::env("PS2_SCALE_AUTO") == "1" && ps2::video_scale() > 2) {
                std::fprintf(stderr, "[gpu] a graphics chip inside the processor: resolution %ux by the screen lowered to 2x\n", ps2::video_scale());
                ps2::set_video_scale(2);
                ps2::os::set_env("PS2_SCALE", "2");
            }
        }
        wgpuAdapterInfoFreeMembers(info);
        if (software && !software_ok) return give_up();
    }
    WGPULimits supported = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter, &supported);
    WGPULimits limits = WGPU_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    g_max_binding_bytes = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    WGPUFeatureName features[3];
    g_timestamps = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    if (!g_timestamps) std::fprintf(stderr, "[gpu] this driver offers no timestamp queries: the graphics chip's time is not measured ([speed] lines)\n");
    if (g_timestamps) features[dd.requiredFeatureCount++] = WGPUFeatureName_TimestampQuery;
    if (hw::enabled() && wgpuAdapterHasFeature(adapter, WGPUFeatureName_DualSourceBlending)) features[dd.requiredFeatureCount++] = WGPUFeatureName_DualSourceBlending;  // stored alpha in one draw; asked for only when the card path is on and the adapter offers it
    // Subgroup operations, for gs.wgsl uni() (with_subgroups): the raster program tells the shader compiler which values are the same in the
    // whole workgroup, and the AMD compiler then keeps them once instead of in every pixel's registers (22/12: a battle on the AMD chip
    // inside a Ryzen at 2x drew 15% faster, the same picture). wgpu-native 29 offers them as its own feature (the standard
    // WGPUFeatureName_Subgroups is not offered, and naga has no `enable subgroups;` yet); Direct3D 12 offers them with DXC only.
    // PS2_GPU_SUBGROUPS=0 does without.
    if (os::env("PS2_GPU_SUBGROUPS") != "0") {
        const WGPUFeatureName sub = static_cast<WGPUFeatureName>(WGPUNativeFeature_Subgroup);
        g_subgroups = wgpuAdapterHasFeature(adapter, sub);
        if (g_subgroups) features[dd.requiredFeatureCount++] = sub;
    }
    std::fprintf(stderr, "[gpu] subgroup operations: %s\n", g_subgroups ? "on" : os::env("PS2_GPU_SUBGROUPS") == "0" ? "off (PS2_GPU_SUBGROUPS=0)" : "not offered by this adapter");
    dd.requiredFeatures = features;
    dd.uncapturedErrorCallbackInfo.callback = on_error;
    bool device_done = false;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowSpontaneous;
    dcb.callback = [](WGPURequestDeviceStatus status, WGPUDevice d, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(out) = d;
        else std::fprintf(stderr, "[gpu] device: %.*s\n", static_cast<int>(message.length), message.data);
        *static_cast<bool *>(done) = true;
    };
    dcb.userdata1 = &g_device;
    dcb.userdata2 = &device_done;
    wgpuAdapterRequestDevice(adapter, &dd, dcb);
    while (!device_done) pump();
    if (!g_device) {
        std::fprintf(stderr, "[gpu] no device on %s\n", name);
        return give_up();
    }
    g_adapter = adapter;
    // The requested backend mask may include DX12 even when wgpu selects Metal or Vulkan.
    g_dx12_compiler = selected_dx12 ? (dxc_dll.empty() ? "FXC" : "DXC") : nullptr;
    return true;
}

static bool compile_pipelines();

bool init(Mode m) {
    if (m == Mode::off) return false;
    stat::init();
    hwcache::init();
    struct Try {
        std::uint32_t backends;  // WGPUInstanceBackend flags (the web build has none)
        const char *name;
    };
    std::vector<Try> order;
    bool forced = false;
#ifdef __EMSCRIPTEN__
    order.push_back({0, "WebGPU"});
#else
    // PS2_GPU_BACKEND=vulkan, dx12 or d3d12 (any letter case) picks the graphics API and nothing else is tried. Another value is said so
    // and ignored. Unset: Windows tries Direct3D 12 first and Vulkan if that cannot start (docs/speed.md: on the Intel laptop Direct3D 12
    // draws the same pictures 18 to 52 % faster than Vulkan); elsewhere wgpu picks. The log line "[gpu] ... on <API>" names the API used.
    if (std::string backend = os::env("PS2_GPU_BACKEND"); !backend.empty()) {
        for (char &c : backend) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (backend == "vulkan") order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"}), forced = true;
        else if (backend == "dx12" || backend == "d3d12") order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"}), forced = true;
        else std::fprintf(stderr, "[gpu] PS2_GPU_BACKEND=%s is not vulkan, dx12 or d3d12: ignored\n", os::env("PS2_GPU_BACKEND").c_str());
    }
    if (order.empty()) {
#ifdef _WIN32
        if (hw::enabled()) {  // PS2_GPU_HW=1: on the one Windows laptop tried the card path ran faster on Vulkan while the painter is faster on Direct3D 12; PS2_GPU_BACKEND still wins.
            order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
            order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
        } else
        {
            order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
            order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
        }
#else
        order.push_back({WGPUInstanceBackend_Primary, "the best API"});
#endif
    }
#endif
    // First round: real graphics chips only; second round (when there is more than one API to try): software adapters too.
    const Try *chosen = nullptr;
    const std::string dxc = find_dxc();
    for (int round = 0; round < 2 && !chosen; ++round) {
        for (const Try &t : order) {
#ifdef __EMSCRIPTEN__
            const bool dx12 = false;  // the browser picks the graphics API; the web build has no WGPUInstanceBackend flags
#else
            const bool dx12 = (t.backends & WGPUInstanceBackend_DX12) != 0;
#endif
            // DXC where Direct3D 12 may run; if that cannot start with it, the same API is tried again with FXC before the next API.
            bool opened = dx12 && !dxc.empty() && open_backend(t.backends, t.name, round == 1 || order.size() == 1, dxc);
            if (!opened) {
                if (dx12 && !dxc.empty()) std::fprintf(stderr, "[gpu] Direct3D 12 could not start with DXC: trying FXC\n");
                opened = open_backend(t.backends, t.name, round == 1 || order.size() == 1, std::string());
            }
            if (opened) {
                chosen = &t;
                break;
            }
        }
        if (order.size() == 1) break;
    }
    if (!chosen) return false;
    if (forced) std::fprintf(stderr, "[gpu] graphics API: %s (asked for by PS2_GPU_BACKEND)\n", chosen->name);
    else if (chosen == &order[0] && order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (the default on Windows%s; PS2_GPU_BACKEND=vulkan or dx12 picks)\n", chosen->name,
                 hw::enabled() ? " with PS2_GPU_HW=1" :
                 "");
    else if (order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (%s could not be used, see above)\n", chosen->name, order[0].name);
    if (g_dx12_compiler) std::fprintf(stderr, "[gpu] Direct3D 12 shader compiler: %s (PS2_DX12_COMPILER=fxc|dxc picks)\n", g_dx12_compiler);
    g_queue = wgpuDeviceGetQueue(g_device);

    if (const std::string spec = os::env("PS2_GPU_PROFILE"); !spec.empty()) {
        char path[512] = {};
        unsigned long long a = 0, z = 0;
        if (std::sscanf(spec.c_str(), "%llu,%llu,%511s", &a, &z, path) == 3) {
            g_profile_out = os::open(path, "w");
            g_profile_from = a;
            g_profile_to = z;
        }
    }
    if (const std::string spec = os::env("PS2_GPU_BENCH"); !spec.empty()) {
        unsigned long long at = 0, reps = 20;
        if (std::sscanf(spec.c_str(), "%llu,%llu", &at, &reps) >= 1 && at > 1) {
            g_bench.configured = true;
            g_bench.vblank = at;
            g_bench.reps = std::clamp<unsigned long long>(reps, 1, 500);
        }
    }
    if (const char *scale = std::getenv("PS2_SCALE")) g_scale = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(scale)), 1u, kMaxScale);
    ps2::set_video_scale(g_scale);
    // PS2_SHARP_2D: how upscaled 2D art (text, icons, menus) is filtered, see SHARP in gs.wgsl: 0 plain bilinear, 1 sharp (the
    // default), 2 sharpest
    if (const char *sharp = std::getenv("PS2_SHARP_2D")) g_sharp_2d = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(sharp)), 0u, 2u);
    g_scale_edges = os::env("PS2_SCALE_EDGES") != "0";
    g_copy_words = (1u << 20) * g_scale * g_scale;
    if (const int tile = std::atoi(os::env("PS2_TILE").c_str()); tile == 4 || tile == 8 || tile == 16) g_tile_env = tile;
    g_tile = tile_for_scale(g_scale);
    g_strips = os::env("PS2_GPU_STRIPS") == "1";
    // PS2_GPU_STRIPS_RATIO: a batch gets lists per strip when they hold at most this many times the entries of its lists per tile (4 or more: always)
    const std::string strip_ratio = os::env("PS2_GPU_STRIPS_RATIO");
    g_strip_ratio = strip_ratio.empty() ? g_strip_ratio : std::atof(strip_ratio.c_str());
    tiles::configure(static_cast<int>(g_scale), g_tile, g_strips, g_strip_ratio);
    g_strips = tiles::strips() != 0;  // not with 16-pixel tiles
    if (g_strips) std::fprintf(stderr, "[gpu] tile lists per strip of two rows (PS2_GPU_STRIPS=1)\n");
    // Split tiles: forced by PS2_GPU_STRIPS=2, off with 0 or 1, and on by default on Intel graphics (measured faster there, not slower elsewhere in the tests)
    const std::string strips_env = os::env("PS2_GPU_STRIPS");
    const bool split_intel_default = strips_env.empty() && g_vendor_id == 0x8086;
    g_split_wanted = (strips_env == "2" || split_intel_default) && !hw::enabled();
    g_split = g_split_wanted && (g_tile == 4 || g_tile == 8);
    g_split_why = split_intel_default ? "Intel default; PS2_GPU_STRIPS=0 turns it off" : "PS2_GPU_STRIPS=2";
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_swizzle = tables;
    if (!os::env("PS2_EXACT_SELFTEST").empty()) exact_selftest();
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_cache = make_buffer(static_cast<std::uint64_t>(kCacheWords) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    init_tex_overrides();
    load_button_overlays();
    // a texture pack (or a texture dump) needs the big override space; the button icons alone fit in the least one
    const bool texture_pack = !g_pcsx_index.empty() || !g_tex_index.empty() || g_tex_dump_enabled;
    if (g_tex_overrides_enabled && texture_pack) {
        // as much override space as the device's storage binding allows, at most 240 Mi words, at least the old 28 Mi
        const std::uint64_t fixed = static_cast<std::uint64_t>(kCachedWords) + kDecodedWords;
        std::uint64_t room = g_max_binding_bytes / 4 > fixed ? g_max_binding_bytes / 4 - fixed : 0;
        room = std::min<std::uint64_t>(room, 240ull << 20);  // the offsets stay under 2^28 words
        g_override_words = static_cast<std::uint32_t>(std::max<std::uint64_t>(room, kDecodedOverrideWords));
        if (const int mb = std::atoi(os::env("PS2_TEX_SPACE_MB").c_str()); mb > 0)  // (tests: the space comes round sooner)
            g_override_words = std::min<std::uint32_t>(g_override_words, static_cast<std::uint32_t>(mb) << 18);
    } else if (g_tex_overrides_enabled) {
        g_override_words = kDecodedOverrideWords;
    }
    const WGPUBufferUsage decoded_usage = WGPUBufferUsage_Storage | (g_tex_overrides_enabled ? WGPUBufferUsage_CopyDst : 0);
    // the kept textures, then this submit's pictures (plus override space only when overrides are on); when the device cannot hold it
    // (integrated graphics with little video memory), the override space is halved until it fits, down to 4 Mi words
    for (;;) {
        const std::uint64_t decoded_words = static_cast<std::uint64_t>(kCachedWords) + kDecodedWords + (g_tex_overrides_enabled ? g_override_words : 0);
        g_decoded = make_buffer_checked(decoded_words * 4, decoded_usage);
        if (g_decoded || !g_tex_overrides_enabled || g_override_words <= (4u << 20)) break;
        std::fprintf(stderr, "[gpu] the graphics card has no room for %u MB of HD texture space: trying half\n", static_cast<unsigned>((static_cast<std::uint64_t>(g_override_words) * 4) >> 20));
        g_override_words /= 2;
    }
    if (!g_decoded) {
        std::fprintf(stderr, "[gpu] the graphics card has not enough free memory for the texture buffers (try a lower resolution, or close other programs)\n");
        g_decoded = make_buffer(static_cast<std::uint64_t>(kCachedWords) * 4 + kDecodedWords * 4 + (g_tex_overrides_enabled ? static_cast<std::uint64_t>(g_override_words) * 4 : 0), decoded_usage);
    }
    if (g_tex_overrides_enabled)
        std::fprintf(stderr, "[gpu] HD texture space: %u MB%s\n", static_cast<unsigned>((static_cast<std::uint64_t>(g_override_words) * 4) >> 20), texture_pack ? "" : " (button icons only, no texture pack)");
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    if (const char *cache = std::getenv("PS2_DECODE_CACHE")) g_dec_on = std::atoi(cache) != 0, g_dec_small = std::atoi(cache) != 2;  // 0 off, 2 not for small batches
    g_dec_stat = !os::env("PS2_DECODE_CACHE_STAT").empty();
    dec_reset();
    g_cache_copy.assign(kCacheWords, 0);
    g_readback = make_buffer(static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (g_timestamps) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kTsBatch * kTsBatches * kTsSlotQueries;
        g_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_query_resolve = make_buffer(kTsBatch * kTsBatches * 256ull, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
        for (std::uint32_t b = 0; b < kTsBatches; ++b) {
            g_query_read[b] = make_buffer(kTsBatch * 32ull, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
            g_ts_state[b].store(0, std::memory_order_relaxed);
        }
        // the timestamps' unit: wgpu hands Vulkan's ticks as they are (1 ns on NVIDIA, longer elsewhere: the Radeon inside a Ryzen 7950X3D
        // said 0.8 ms a picture where the bench measured 11.6). PS2_GPU_TICK_NS=<ns> sets it (tests).
        const float period = wgpuQueueGetTimestampPeriod(g_queue);
        if (const std::string forced = os::env("PS2_GPU_TICK_NS"); !forced.empty()) g_ts_ns_per_tick = std::max(0.001, std::atof(forced.c_str()));
        else if (period > 0.0f && period < 1000.0f) g_ts_ns_per_tick = period;
        std::fprintf(stderr, "[gpu] timestamps: %.4f ns a tick (the queue's period %.4f)%s\n", g_ts_ns_per_tick, static_cast<double>(period),
                     os::env("PS2_GPU_TICK_NS").empty() ? "" : " (PS2_GPU_TICK_NS)");
    }

    WGPUBindGroupLayoutEntry le[8] = {};
    const WGPUBufferBindingType types[8] = {WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Uniform,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage};
    for (int i = 0; i < 8; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    if (!compile_pipelines()) return false;
    ensure_capacity();
    if (hw::enabled() && !g_bench.configured && os::env("PS2_GPU_HW_LIVE") != "0") {  // PS2_GPU_HW=1 without the bench draws the running game's plain shapes on the card
        hw::Context hc{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_cache, g_layout, {}, kUpload, kLoadClut, kRaster, kDecode, kSnapshot, g_scale, nullptr, bytes_of_vram(), kGsShader};
        g_live = hw::live_init(hc);
    }
    g_mode = m;
    g_current_mode = m;
    return true;
}

// The WGSL text with these overrides written in as constants ("override NAME: type = ...;" -> "const NAME: type = value;"), for the
// versions of the draw program with PS2_GPU_VARIANT_TEXT=1. An override the text lacks is skipped; one not listed keeps its default.
static std::string specialise(const std::string &text, const std::vector<std::pair<const char *, double>> &values) {
    std::string out = text;
    for (const auto &[name, value] : values) {
        const std::string key = std::string("override ") + name + ":";
        std::size_t at = out.find(key);
        while (at != std::string::npos && at > 0 && out[at - 1] != '\n') at = out.find(key, at + 1);   // (a declaration starts its line)
        if (at == std::string::npos) continue;
        const std::size_t semi = out.find(';', at);
        if (semi == std::string::npos) continue;
        const std::size_t eq = out.find('=', at);
        std::string type = out.substr(at + key.size(), (eq < semi ? eq : semi) - at - key.size());
        type.erase(0, type.find_first_not_of(' '));
        type.erase(type.find_last_not_of(' ') + 1);
        char literal[64];
        if (type == "bool") std::snprintf(literal, sizeof literal, "%s", value != 0.0 ? "true" : "false");
        else if (type == "u32") std::snprintf(literal, sizeof literal, "%lluu", static_cast<unsigned long long>(value));
        else if (type == "i32") std::snprintf(literal, sizeof literal, "%lldi", static_cast<long long>(value));
        else if (type == "f32") {
            std::snprintf(literal, sizeof literal, "%.9g", value);
            if (!std::strpbrk(literal, ".eE")) std::strcat(literal, ".0");
            std::strcat(literal, "f");
        } else continue;
        out.replace(at, semi - at, "const " + std::string(name) + ": " + type + " = " + literal);
    }
    // the others keep their defaults, written in the same way
    for (std::size_t at = out.find("\noverride "); at != std::string::npos; at = out.find("\noverride ", at + 1)) {
        const std::size_t end = out.find('\n', at + 1), eq = out.find('=', at);
        if (eq < end) out.replace(at + 1, 8, "const");
    }
    return out;
}

// gs.wgsl's uni() with subgroupBroadcastFirst in it, when the device has subgroup operations (g_subgroups). A text without the marker
// (an outside shader, PS2_GS_SHADER) stays as it is.
static std::string with_subgroups(std::string text) {
    static const std::string plain = "return v;  // (uni)", broadcast = "return subgroupBroadcastFirst(v);  // (uni)";
    if (!g_subgroups) return text;
    const std::size_t at = text.find(plain);
    if (at != std::string::npos) text.replace(at, plain.size(), broadcast);
    return text;
}

static bool compile_pipelines() {
    // PS2_GS_SHADER=<file>: use this WGSL text instead of the built-in one (shader experiments without a rebuild)
    std::string shader_text;
    if (const std::string path = os::env("PS2_GS_SHADER"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "rb")) {
            char buffer[65536];
            for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) shader_text.append(buffer, n);
            const bool read_error = std::ferror(f) != 0;
            std::fclose(f);
            if (read_error || shader_text.empty()) {
                std::fprintf(stderr, "[gpu] PS2_GS_SHADER: %s %s, using the built-in shader\n", read_error ? "cannot finish reading" : "empty file", path.c_str());
                shader_text.clear();
            } else {
                std::fprintf(stderr, "[gpu] shader from %s (%zu bytes)\n", path.c_str(), shader_text.size());
            }
        } else {
            std::fprintf(stderr, "[gpu] PS2_GS_SHADER: cannot read %s, using the built-in shader\n", path.c_str());
        }
    }
    const std::string module_text = with_subgroups(shader_text.empty() ? std::string(kGsShader) : shader_text);
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = WGPUStringView{module_text.data(), module_text.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    // DXC and the other compilers fuse a*b+c differently; with DXC the shader spells the fused sums out (EXPLICIT_FMA in gs.wgsl).
    // Since 2026-12-20 also on Vulkan (and every compiler but FXC, which fuses as the reference): the graphics drivers fuse their own
    // way too, and Mesa's for AMD cards under Linux (Tiago, the Steam Deck) is not the one the pictures were checked with. On an NVIDIA
    // card under Vulkan the pictures are the same byte for byte with and without (FFX, Tiago's save at frames 37470 and 37500), so the
    // sums written out cost nothing there and give every card the same arithmetic. PS2_EXPLICIT_FMA=0 turns it off, =1 forces it.
    const bool fxc = g_dx12_compiler && std::strcmp(g_dx12_compiler, "FXC") == 0;
    const bool explicit_fma = os::env("PS2_EXPLICIT_FMA") == "1" || (!fxc && os::env("PS2_EXPLICIT_FMA") != "0");
    if (explicit_fma) std::fprintf(stderr, "[gpu] shader sums written as fma() (%s)\n", g_dx12_compiler ? g_dx12_compiler : "all compilers but FXC; PS2_EXPLICIT_FMA=0: not");
    const auto compile_start = std::chrono::steady_clock::now();
#ifdef __EMSCRIPTEN__
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
#else
    // wgpu normally adds its own run-time checks to the shader: every buffer index clamped where the graphics API does not
    // bound it already, and a counter in every loop that breaks out after very many rounds. gs.wgsl keeps its indices inside
    // its buffers itself (the explicit bounds there) and all its loops end, so PS2_GPU_TRUSTED=1 makes
    // the built-in draw program without them (wgpu-native's wgpuDeviceCreateShaderModuleTrusted). On by default only for Intel graphics on Windows (trusted.hpp), where it was measured (a laptop); a shader loaded with PS2_GS_SHADER always keeps the checks.
#ifdef _WIN32
    const bool is_windows = true;
#else
    const bool is_windows = false;
#endif
    const char *trusted_why = "";
    // (PS2_GS_SHADER_TRUSTED=1 lets a shader loaded from a file go without them too, so a shader experiment is timed as the built-in one runs)
    const bool trusted = (shader_text.empty() || os::env("PS2_GS_SHADER_TRUSTED") == "1") &&
                         trusted_shader(g_vendor_id, is_windows, os::env("PS2_GPU_TRUSTED"), &trusted_why);
    if (trusted) std::fprintf(stderr, "[gpu] draw program without wgpu's run-time checks (%s)\n", trusted_why);
    WGPUShaderModule module = trusted ? wgpuDeviceCreateShaderModuleTrusted(g_device, &md, WGPUShaderRuntimeChecks_None) : wgpuDeviceCreateShaderModule(g_device, &md);
#endif
#ifdef __EMSCRIPTEN__
    const bool module_trusted = false;
#else
    const bool module_trusted = trusted;
#endif
    // a shader loaded with PS2_GS_SHADER may lack the later constants; TILE, EXPLICIT_FMA, SHARP, EDGE_CLAMP and HAS_MIP are listed only when it declares them
    const bool has_tile = shader_text.empty() || shader_text.find("override TILE") != std::string::npos;
    const bool has_fma = shader_text.empty() || shader_text.find("override EXPLICIT_FMA") != std::string::npos;
    const bool has_mip = shader_text.empty() || shader_text.find("override HAS_MIP") != std::string::npos;
    const bool has_sharp = shader_text.empty() || shader_text.find("override SHARP") != std::string::npos;
    const bool has_edges = shader_text.empty() || shader_text.find("override EDGE_CLAMP") != std::string::npos;
    const bool has_cells = shader_text.empty() || shader_text.find("override CELL_CLAMP") != std::string::npos;
    // PS2_CELL_CLAMP=0: no cell clamp for quads cut from a sheet of cells (gs.wgsl cell_clamp; the fog of Final Fantasy X)
    static const bool cells = os::env("PS2_CELL_CLAMP") != "0";
    const bool has_layers = shader_text.empty() || shader_text.find("override LAYER_2D") != std::string::npos;
    // PS2_LAYER_2D=0: big 2D pieces drawn one to one are read along their contours like the small ones (gs.wgsl big_piece; the line down
    // Final Fantasy X's field backgrounds at 2x and up)
    static const bool layers = os::env("PS2_LAYER_2D") != "0";
    // PS2_CELL_COVER=1: a cell of a sheet is also covered at the console pixel's centre along its border (gs.wgsl cellq); off since
    // 19/12: beside a neighbour drawn otherwise it left a gap, a bright line in Zanarkand's sky (the reads stay in the cell either way)
    const bool has_cover = shader_text.empty() || shader_text.find("override CELL_COVER") != std::string::npos;
    static const bool cover = os::env("PS2_CELL_COVER") == "1";
    // PS2_MIN_FILTER=1: textures seen small are read at four places over each sample (gs.wgsl MIN_FILTER; tests, 2026-12-20)
    const bool has_min = shader_text.empty() || shader_text.find("override MIN_FILTER") != std::string::npos;
    static const bool min_filter = os::env("PS2_MIN_FILTER") == "1";
    static bool min_told = false;
    if (min_filter && !min_told) {
        min_told = true;
        std::fprintf(stderr, "[gpu] distant textures smooth: a texture seen small is read at four places (keys.ini distant_textures, PS2_MIN_FILTER)\n");
    }
    // PS2_NEAREST_EPS=<texels>: the nudge before a nearest read's floor (gs.wgsl NEAREST_EPS, default 1/512; tests: 0 = none, a negative
    // value rounds down like the AMD cards on Linux did, 2026-12-20)
    const bool has_eps = shader_text.empty() || shader_text.find("override NEAREST_EPS") != std::string::npos;
    static const double nearest_eps = [] {
        const std::string v = os::env("PS2_NEAREST_EPS");
        return v.empty() ? 1.0 / 512.0 : std::clamp(std::atof(v.c_str()), -0.01, 0.01);
    }();
    // PS2_UPSCALED_FAST=0: the bilinear reads of an upscaled 32-bit picture go through the general fetch, as before 21/12 (gs.wgsl UPSCALED_FAST)
    const bool has_upfast = shader_text.empty() || shader_text.find("override UPSCALED_FAST") != std::string::npos;
    static const bool upscaled_fast = os::env("PS2_UPSCALED_FAST") != "0";
    // PS2_GS_EARLY_READS=0: plot reads the frame and the depth where it used to, each read on its own (gs.wgsl EARLY_READS, 21/12)
    const bool has_early = shader_text.empty() || shader_text.find("override EARLY_READS") != std::string::npos;
    static const bool early_reads = os::env("PS2_GS_EARLY_READS") != "0";
    const bool has_strips = shader_text.empty() || shader_text.find("override STRIPS") != std::string::npos;
    const bool has_split = shader_text.empty() || shader_text.find("override SPLIT") != std::string::npos;
    if (g_split && !has_split) {  // a shader from a file without SPLIT: whole tiles
        std::fprintf(stderr, "[gpu] the shader has no SPLIT, so every tile is drawn by one workgroup\n");
        g_split = g_split_wanted = false;
    }
    if (g_split) std::fprintf(stderr, "[gpu] split tiles: a workgroup per two rows, lists per tile (%s)\n", g_split_why);
    g_upload_blocks = os::env("PS2_GPU_UPLOAD_BLOCKS") != "0" && (shader_text.empty() || shader_text.find("PS2_GPU_UPLOAD_BLOCKS") != std::string::npos);
    g_upload_block_test = os::env("PS2_UPLOAD_BLOCK_TEST") != "0";
    if (g_upload_blocks) std::fprintf(stderr, "[gpu] uploads in 8 x 8 squares (PS2_GPU_UPLOAD_BLOCKS=0 turns it off)\n");
    if (g_strips && !has_strips) {  // a shader from a file that cannot read lists per strip: back to lists per tile (no list is built yet)
        std::fprintf(stderr, "[gpu] the shader has no STRIPS, so the tile lists are kept per tile\n");
        g_strips = false;
        tiles::configure(static_cast<int>(g_scale), g_tile, false);
    }
    const int scale = static_cast<int>(g_scale), tile = g_tile;
    const std::uint32_t sharp = g_sharp_2d;
    const bool edges = g_scale_edges;
    // `mip`: the draw program that reads mipmap levels (HAS_MIP in gs.wgsl); without it the program is the plain one. `strips`: the draw program for
    // lists per strip (STRIPS in gs.wgsl, PS2_GPU_STRIPS)
    const bool has_variants = shader_text.empty() || shader_text.find("override V_TEX") != std::string::npos;
    // The constants of a program: given to wgpu with the plain programs (make_pipeline), written into the text for the versions
    // (make_variant). A shader loaded with PS2_GS_SHADER may lack the later ones; each is listed only when the shader declares it.
    auto constants_of = [=](bool mip, bool strips, int variant) {
        std::vector<std::pair<const char *, double>> list;
        const auto set = [&](bool declared, const char *key, double value) {
            if (declared) list.emplace_back(key, value);
        };
        set(true, "SCALE", static_cast<double>(scale));
        set(has_tile, "TILE", static_cast<double>(tile));
        set(has_fma, "EXPLICIT_FMA", explicit_fma ? 1.0 : 0.0);
        set(has_sharp, "SHARP", static_cast<double>(sharp));
        set(has_edges, "EDGE_CLAMP", edges ? 1.0 : 0.0);
        set(has_cells, "CELL_CLAMP", cells ? 1.0 : 0.0);
        set(has_layers, "LAYER_2D", layers ? 1.0 : 0.0);
        set(has_cover, "CELL_COVER", cover ? 1.0 : 0.0);
        set(has_min, "MIN_FILTER", min_filter ? 1.0 : 0.0);
        set(has_eps, "NEAREST_EPS", nearest_eps);
        set(has_mip, "HAS_MIP", mip ? 1.0 : 0.0);
        set(has_upfast, "UPSCALED_FAST", upscaled_fast ? 1.0 : 0.0);
        set(has_early, "EARLY_READS", early_reads ? 1.0 : 0.0);
        if (variant != kVariantAll) {   // a version of the draw program (raster_variant): the parts the batch cannot need left out
            static const char *const kNames[kVariantBits] = {"V_TEX", "V_SPRITE_TEX", "V_TRI_2D", "V_CELL", "V_DEC", "V_UPSCALED", "V_TRI", "V_LINE", "V_SPRITE"};
            for (int i = 0; i < kVariantBits; ++i) set(has_variants, kNames[i], (variant >> i) & 1 ? 1.0 : 0.0);
        }
        set(has_strips, "STRIPS", strips && !g_split ? 1.0 : 0.0);  // (the plain programs get false and TILE rows)
        set(has_split, "SPLIT", strips && g_split ? 1.0 : 0.0);       // the strip programs of split tiles (PS2_GPU_STRIPS=2)
        set(has_strips, "ROWS", strips ? 2.0 : static_cast<double>(tile));
        return list;
    };
    auto make_pipeline = [=](int entry, bool mip, bool strips = false, int variant = kVariantAll) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_pipeline_layout;
        cd.compute.module = module;
        cd.compute.entryPoint = view(kEntryPoints[entry]);
        const auto list = constants_of(mip, strips, variant);
        WGPUConstantEntry constants[32];
        std::size_t count = 0;
        for (const auto &[key, value] : list) {
            if (count >= 32) break;
            constants[count] = WGPU_CONSTANT_ENTRY_INIT;
            constants[count].key = view(key);
            constants[count].value = value;
            ++count;
        }
        cd.compute.constantCount = count;
        cd.compute.constants = constants;
        return wgpuDeviceCreateComputePipeline(g_device, &cd);
    };
    // A version of the draw program (ask_variant): the module with the version's constants, or (PS2_GPU_VARIANT_TEXT=1) a module of
    // its own from the text with every constant written in
    const auto text = std::make_shared<const std::string>(module_text);
    auto make_variant = [=](int slot) -> WGPUComputePipeline {
        const bool mip = slot >= kVariants;
        if (!variants_text()) return make_pipeline(kRaster, mip, false, slot & kVariantAll);
        const std::string code = specialise(*text, constants_of(mip, false, slot & kVariantAll));
        WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
        src.code = WGPUStringView{code.data(), code.size()};
        WGPUShaderModuleDescriptor d = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        d.nextInChain = &src.chain;
#ifdef __EMSCRIPTEN__
        WGPUShaderModule m = wgpuDeviceCreateShaderModule(g_device, &d);
#else
        WGPUShaderModule m = module_trusted ? wgpuDeviceCreateShaderModuleTrusted(g_device, &d, WGPUShaderRuntimeChecks_None) : wgpuDeviceCreateShaderModule(g_device, &d);
#endif
        if (!m) return nullptr;
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_pipeline_layout;
        cd.compute.module = m;
        cd.compute.entryPoint = view(kEntryPoints[kRaster]);
        WGPUComputePipeline p = wgpuDeviceCreateComputePipeline(g_device, &cd);
        wgpuShaderModuleRelease(m);
        return p;
    };
    // The mipmap variant of the draw program: most games never use it, and on FXC it would double the start. Built in a thread beside the
    // plain programs and the game's own start (the browser build has none and does it after them); a batch with a mipmap table waits for
    // it (pipeline_of).
    if (g_raster_mip_thread) {
        if (g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
        delete g_raster_mip_thread;
        g_raster_mip_thread = nullptr;
    }
    if (g_raster_mip) wgpuComputePipelineRelease(g_raster_mip);
    if (g_raster_strips) wgpuComputePipelineRelease(g_raster_strips);
    if (g_raster_strips_mip) wgpuComputePipelineRelease(g_raster_strips_mip);
    for (int i = 0; i < kPipelines; ++i) {
        if (g_pipelines[i]) wgpuComputePipelineRelease(g_pipelines[i]);
        g_pipelines[i] = nullptr;
    }
    g_raster_mip = nullptr;
    g_raster_strips = g_raster_strips_mip = nullptr;
    g_raster_mip_ready.store(true, std::memory_order_release);  // nothing to wait for unless the thread below starts
    // the module is released by whoever finishes last: this function after the plain programs, the thread after its one
    auto users = std::make_shared<std::atomic<int>>(has_mip ? 2 : 1);
    const auto release_module = [users, module]() {
        if (users->fetch_sub(1) == 1) wgpuShaderModuleRelease(module);
    };
    {   // the versions of the draw program (ask_variant): built from this text and these constants; those of an earlier build are dropped
        std::shared_ptr<void> hold;   // (the module, for versions as pipeline constants: PS2_GPU_VARIANT_TEXT=0)
        if (has_variants && variants_on()) {
            wgpuShaderModuleAddRef(module);
            hold = std::shared_ptr<void>(module, [](void *m) { wgpuShaderModuleRelease(static_cast<WGPUShaderModule>(m)); });
        }
        std::lock_guard<std::mutex> lock(g_variant_lock);
        g_variant_gen.fetch_add(1);
        for (auto &v : g_variant)
            if (WGPUComputePipeline old = v.exchange(nullptr)) wgpuComputePipelineRelease(old);
        for (auto &a : g_variant_asked) a.store(false);
        for (auto &d : g_variant_done) d.store(false);
        g_variant_queue.clear();
        g_make_variant = nullptr;
        if (hold) g_make_variant = [make_variant, hold](int slot) { return make_variant(slot); };
    }
#ifndef __EMSCRIPTEN__
    if (has_variants && variants_on()) warm_variants();   // (outside the lock: ask_variant takes it)
#endif
    const bool strips = g_strips || g_split;
    const auto build_mip = [make_pipeline, release_module, strips]() {
        const auto start = std::chrono::steady_clock::now();
        g_raster_mip = make_pipeline(kRaster, true);
        if (strips) g_raster_strips_mip = make_pipeline(kRaster, true, true);
        std::fprintf(stderr, "[gpu] mipmap draw program %s in %.0f ms\n", g_raster_mip ? "compiled" : "FAILED (levels are ignored)", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        release_module();
    };
#ifndef __EMSCRIPTEN__
    if (has_mip) {
        g_raster_mip_ready.store(false, std::memory_order_release);
        g_raster_mip_thread = new std::thread(build_mip);
    }
#endif
    for (int i = 0; i < kPipelines; ++i) {
        g_pipelines[i] = make_pipeline(i, false);
        if (!g_pipelines[i]) return false;
    }
    if (strips && !(g_raster_strips = make_pipeline(kRaster, false, true))) return false;
    std::fprintf(stderr, "[gpu] %d shaders compiled in %.0f ms\n", kPipelines, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
#ifdef __EMSCRIPTEN__
    if (has_mip) build_mip();  // the browser build has no threads
#endif
    release_module();
    return true;
}

void draw(const State &st, const Vertex *v, int count) {
    if (g_image.active && !g_image.pending.empty()) flush_image();
    paste_if_due();
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.clut != g_clut_slot
        || (cache.waits && hw::live_ready_changed(cache.ready_seen))
        ) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.clut = g_clut_slot;
        cache.serial = ++g_setup_serials;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.route = g_live ? hw::live_route(cache.setup) : 0;
        cache.look = g_live ? hw::live_look() : -1;
        cache.waits = g_live && cache.route == 0 && hw::live_waits();
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
        if (cache.flags & 2u) {
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const int tex_w = std::max(1 << tw, static_cast<int>(w[18] >> 16) + 1), tex_h = std::max(1 << th, static_cast<int>(w[19] >> 16) + 1);
            cache.tex = region(w[12], w[13], w[14], 0, 0, tex_w - 1, tex_h - 1);
            if (cache.mip_top) {  // the other levels are read too: uploads, palette loads and the cuts below must see their memory as well
                const Range levels = mip_range(w, cache.mip, cache.mip_top);
                cache.tex.add(levels.lo, levels.hi);
            }
        }
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);

    std::uint32_t rec[kPrimWords] = {};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return;
        // the corners, the edge rule and the box as vectors (setup.hpp; tests/draw_setup.cpp checks it against the scalar arithmetic)
        int box[4];
        if (!prim_setup::triangle(rec, box, v, ofx, ofy, samples, setup[10], setup[11], fst, iip)) return;
        minx = box[0];
        miny = box[1];
        maxx = box[2];
        maxy = box[3];
        break;
    }
    case 6: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        minx = std::max(scax0, static_cast<int>(std::ceil(std::min(x0, x1))));
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) - 1);
        miny = std::max(scay0, static_cast<int>(std::ceil(std::min(y0, y1))));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) - 1);
        rec[1] = 1;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attrs(rec, 0, v[0], fst, nullptr);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[1].z;
        break;
    }
    case 1: case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[1] = 2;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[8] = static_cast<std::uint32_t>(steps);
        attrs(rec, 0, v[0], fst, iip ? nullptr : &v[1]);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return;
    }
    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) return;
    if (stat::g_on) stat::shape(st, attr, v, count, flags, minx, miny, maxx, maxy, cache.tex.lo, cache.tex.hi);
    if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {  // PS2_BATCH_LOG=<frame>: every shape of that frame, for working out how the batches could be cut differently offline
        int r[4] = {0, 0, 0, 0};
        const bool ok = (flags & 2u) && texel_rect(setup, v, count, prim, fst, r);
        std::fprintf(stderr, "[shape] box %d %d %d %d tex %d ok %d rect %d %d %d %d tbp %u tpsm %u fbp %u fpsm %u zbp %u zte %d zmsk %d key %llu\n", minx, miny, maxx, maxy, (flags & 2u) ? 1 : 0, ok, r[0], r[1], r[2], r[3], setup[12], setup[14],
                     setup[1], setup[3], setup[5], (flags & 512u) ? 1 : 0, (flags & 32u) ? 1 : 0, static_cast<unsigned long long>(cache.key));
    }

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (b.key != ~0ull && b.key != key) {
        g_why = kWhyKey;
        emit_all();
    }
    int sroute = 0;
    if (g_live) {  // a batch is wholly card or wholly painter, cut at a switch; lines and points are the painter's, a shape the chip draws nothing for goes with the batch it is in
        sroute = (rec[1] & kKindMask) > 1 ? 0 : cache.route;
        if (sroute == 2) sroute = b.prims.empty() ? 0 : b.route;
        if (!b.prims.empty() && sroute != b.route) {
            g_why = kWhyRoute;
            emit_all();
        }
    }
    const Range &tex = cache.tex;
    if (flags & 2u) {
        if (!b.prims.empty()) {
            batch_ranges();
            // A texture made of the upper byte of 32-bit words (PSMT8H, PSMT4HL, PSMT4HH) is not changed by a 24-bit depth buffer: the drawing
            // program writes a PSMZ24 depth value with a 24-bit mask (and/or on the word), so bits 24 to 31 stay as they were. God of War I
            // keeps such a texture in the upper byte of its depth buffer and reads it in hundreds of small draws below deck (docs/gow1.md).
            const std::uint32_t tpsm = setup[14];
            const bool upper_byte = tpsm == PSMT8H || tpsm == PSMT4HL || tpsm == PSMT4HH;
            const bool z_untouched = upper_byte && b.zpsm == PSMZ24;
            // The same holds for a 24-bit colour buffer: write_frame (gs.wgsl) keeps bits 24 to 31 of a PSMCT24 word. Gundam vs. Zeta Gundam
            // keeps its font in the upper byte of its 24-bit colour buffer and reads it in thousands of small draws per menu frame (docs/gvz.md).
            const bool fb_untouched = upper_byte && b.fpsm == PSMCT24;
            const auto written = [&](const Range &t) { return (!fb_untouched && t.overlaps(b.fb_range.lo, b.fb_range.hi)) || (b.zwrite && !z_untouched && t.overlaps(b.z_range.lo, b.z_range.hi)); };
            int rect[4];
            if (written(tex) && cache.mip_top) {
                // The rectangle and word-set tests below know only the base level: a shape that reads other levels too is cut off whenever any level was drawn on.
                g_why = kWhyTexel;
                emit_all();
            } else if (written(tex)) {
                // The tests below are page and box tests. A sprite that reads the memory of the frame in another layout (indices of 8 bits read as the pixels of 32 bits, a
                // texture window with wrap mode 3) is cut off by them although it often touches no word that an earlier shape wrote: exact_clear looks at the words.
                const bool exact_ok = prim == 6 && !shares_frame(setup, b);
                const auto exact_join = [&]() {
                    Range reads;
                    return exact_clear(rec, setup, minx, miny, maxx, maxy, reads) && !(b.zwrite && !z_untouched && reads.overlaps(b.z_range.lo, b.z_range.hi));
                };
                if (!texel_rect(setup, v, count, prim, fst, rect)) {
                    if (!exact_ok || !exact_join()) {
                        g_why = kWhyTexel;
                        emit_all();
                    }
                } else {
                    const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
                    const bool small = rect[2] - rect[0] < 64 && rect[3] - rect[1] < 64;
                    const bool cached = b.texflushes == g_texflushes && small && shares_frame(setup, b);
                    const bool same = shares_frame(setup, b);
                    const bool frame = !cached && (same ? drawn_under(b, rect) : used.overlaps(b.fb_range.lo, b.fb_range.hi));
                    const bool zhit = b.zwrite && !z_untouched && used.overlaps(b.z_range.lo, b.z_range.hi);
                    if ((frame || zhit) && !(frame && !zhit && exact_ok && exact_join())) {
                        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {
                            int hit = -1;
                            const std::size_t n = b.prims.size() / kPrimWords;
                            for (std::size_t i = 0; i < n && hit < 0; ++i) {
                                const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
                                if (rect[0] <= static_cast<int>(hi & 0xFFFFu) && static_cast<int>(lo & 0xFFFFu) <= rect[2] && rect[1] <= static_cast<int>(hi >> 16) && static_cast<int>(lo >> 16) <= rect[3]) hit = static_cast<int>(i);
                            }
                            const std::uint32_t hl = hit >= 0 ? b.prims.data()[hit * kPrimWords + 2] : 0, hh = hit >= 0 ? b.prims.data()[hit * kPrimWords + 3] : 0;
                            std::fprintf(stderr, "[why] prim %d of batch (%zu shapes) type %u: texel rect %d,%d-%d,%d tex bp %u psm %u fb bp %u psm %u same %d cached %d small %d hit shape %d box %u,%u-%u,%u zwrite %d\n", count, n, prim, rect[0], rect[1], rect[2], rect[3],
                                         setup[12], setup[14], setup[1], setup[3], same, cached, small, hit, hl & 0xFFFFu, hl >> 16, hh & 0xFFFFu, hh >> 16, b.zwrite);
                        }
                        g_why = frame ? (same ? kWhyUnder : kWhyOverlap) : kWhyZ;
                        emit_all();
                    }
                }
            }
        }
    }
    if (b.prims.empty()) {
        b.texflushes = g_texflushes;
        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;
        b.route = sroute;
        b.rx1 = -2;
    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const std::size_t setups = b.setups.size() / kSetupWords;
    // (a shape all of whose pixels read level 0 with MMAG's filter goes without the setup's mipmap words: mip_unused)
    static const std::uint32_t kNoMip[kMipWords] = {};
    const bool no_mip = cache.mip[0] && mip_unused(cache.mip, v, count, fst);
    const std::uint32_t *const mip = no_mip ? kNoMip : cache.mip;
    std::uint32_t setup_index;
    if (setups && b.setup_serial == cache.serial && b.setup_no_mip == no_mip) {
        // the setup words did not change since the shape that wrote the last entry (the cache is only rebuilt in the block at the top)
        setup_index = static_cast<std::uint32_t>(setups - 1);
    } else {
        if (setups && std::memcmp(b.setups.data() + (setups - 1) * kSetupWords, setup, kSetupWords * 4) == 0 &&
            std::memcmp(b.mips.data() + (setups - 1) * kMipWords, mip, kMipWords * 4) == 0) {
            setup_index = static_cast<std::uint32_t>(setups - 1);
        } else {
            setup_index = static_cast<std::uint32_t>(setups);
            b.setups.insert(b.setups.end(), setup, setup + kSetupWords);
            b.mips.insert(b.mips.end(), mip, mip + kMipWords);
            if (mip[0]) {
                b.any_mip = true;
                ++(cache.mip_top ? g_mip_setups : g_filter_setups);
            }
        }
        b.setup_serial = cache.serial;
        b.setup_no_mip = no_mip;
    }
    if (mip[0]) ++(cache.mip_top ? g_mip_shapes : g_filter_shapes);
    if (no_mip) ++g_trimmed_shapes;
    if (flags & 2u) {
        if (g_batch_reads.empty() || g_batch_reads.back().lo != tex.lo || g_batch_reads.back().hi != tex.hi) {
            bool known = false;
            for (const Range &t : g_batch_reads) known = known || (t.lo <= tex.lo && tex.hi <= t.hi);
            if (!known) g_batch_reads.push_back(tex);
        }
    }
    // Upscaled, a bilinear texture the GS drew itself (a copy of the picture for an effect) holds SCALE x SCALE samples per texel: the
    // shader then filters between those samples instead of between whole texels (kUpscaledSource, sample_upscaled in gs.wgsl). Only
    // the texels this shape reads count: a big texture may reach round to the frame buffer without reading it.
    if (g_scale > 1 && (flags & 2u) && (flags & 16384u)) {
        int rect[4];
        if (texel_rect(setup, v, count, prim, fst, rect)) {
            const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
            const Range texels = pages(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
            if ((rendered(texels) && !high_texture_flat(setup[14], texels)) || (!b.prims.empty() && used.overlaps(b.fb_range.lo, b.fb_range.hi)))
                rec[1] |= kUpscaledSource;
        }
    }
    // A point-sampled sprite that reads memory a draw or a copy wrote last (kRenderedSource) is not a picture the game keeps at the
    // console's size: gs.wgsl must not smooth it between whole texels ("photo", for Final Fantasy X's pause screen, which the game
    // uploads each frame). Final Fantasy X's underwater wave pass first copies the frame that way (a 512 x 416 sprite into 0x2100), and
    // that smoothing made the copy, and so every picture under water, look pixelated at 2x and up.
    if (g_scale > 1 && (flags & 2u) && !(flags & 16384u) && fst && (rec[1] & kKindMask) == 1) {
        int rect[4];
        if (!texel_rect(setup, v, count, prim, fst, rect) || !all_uploaded(pages(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3])))
            rec[1] |= kRenderedSource;
    }
    // A big sprite that blends the frame buffer with itself moved by a few pixels (kSelfShift): Final Fantasy X's underwater battles
    // blend the picture 50/50 with itself 2 pixels down and right (FIX 0x40) to soften it. At the console's size that reads as a
    // slight blur; upscaled, the same 2 pixels are 2 x SCALE screen pixels and every character showed twice. gs.wgsl moves the copy
    // by that many of its own samples instead, so the softening stays as small on screen as it was on the console.
    if (g_scale > 1 && (flags & 2u) && (flags & 8u) && fst && (rec[1] & kKindMask) == 1 && count >= 2 && setup[12] == setup[1] &&
        setup[13] == setup[2] && setup[14] == setup[3]) {
        const Vertex &p0 = v[count - 2], &p1 = v[count - 1];
        const float x0 = sx(p0), y0 = sy(p0), x1 = sx(p1), y1 = sy(p1);
        const float o[4] = {static_cast<float>(p0.u) / 16.0f - x0, static_cast<float>(p0.v) / 16.0f - y0,
                            static_cast<float>(p1.u) / 16.0f - x1, static_cast<float>(p1.v) / 16.0f - y1};
        bool few = true, moved = false;
        for (float d : o) {
            few = few && std::fabs(d) <= 8.0f;
            moved = moved || std::fabs(d) >= 0.25f;
        }
        if (few && moved && std::fabs(x1 - x0) >= 256.0f && std::fabs(y1 - y0) >= 128.0f) rec[1] |= kSelfShift;
    }
    // PS2_DRAW_TRACE=<frame>[,x0,y0,x1,y1]: each textured shape of that frame (in that part of the screen): screen box, texels read
    // (u/v), TEX0 and CLAMP, to find which texture a piece of the picture comes from
    {
        // (<frame>-<last frame> traces a range of frames; each line then names its frame)
        static int trace_box[4] = {0, 0, 1 << 30, 1 << 30};
        static long long trace_last = -1;
        static const long long trace_at = [] {
            const std::string t = os::env("PS2_DRAW_TRACE");
            if (t.empty()) return -1LL;
            long long f = -1;
            if (std::sscanf(t.c_str(), "%lld-%lld,%d,%d,%d,%d", &f, &trace_last, &trace_box[0], &trace_box[1], &trace_box[2], &trace_box[3]) >= 2) return f;
            trace_last = -1;
            if (std::sscanf(t.c_str(), "%lld,%d,%d,%d,%d", &f, &trace_box[0], &trace_box[1], &trace_box[2], &trace_box[3]) < 1) return -1LL;
            return f;
        }();
        static unsigned traced = 0;
        static const bool trace_plain = os::env("PS2_DRAW_TRACE_ALL") == "1";  // also the shapes without a texture ("notex", kind 0-3)
        const long long now_frame = static_cast<long long>(ps2::frames_run());
        if (trace_at >= 0 && !(flags & 2u) && trace_plain && traced < 20000 &&
            (trace_last < 0 ? now_frame == trace_at : now_frame >= trace_at && now_frame <= trace_last) && maxx >= trace_box[0] &&
            minx <= trace_box[2] && maxy >= trace_box[1] && miny <= trace_box[3]) {
            ++traced;
            std::fprintf(stderr, "[trace] f%lld box %d-%d x %d-%d notex kind %u flags %04X fb %x\n", now_frame, minx, maxx, miny, maxy, rec[1] & kKindMask, flags, setup[1]);
        }
        if (trace_at >= 0 && (flags & 2u) && traced < 20000 && (trace_last < 0 ? now_frame == trace_at : now_frame >= trace_at && now_frame <= trace_last) && maxx >= trace_box[0] &&
            minx <= trace_box[2] && maxy >= trace_box[1] && miny <= trace_box[3]) {
            ++traced;
            float u0 = -1, v0 = -1, u1 = -1, v1 = -1;
            texel_extent(setup, v, count, prim, fst, u0, v0, u1, v1);
            std::fprintf(stderr, "[trace] f%lld box %d-%d x %d-%d uv %.1f-%.1f x %.1f-%.1f fst %d tbp %x tbw %u psm %x %ux%u cpsm %x csa %x clamp %x %x %x fb %x\n",
                         now_frame, minx, maxx, miny, maxy, u0, u1, v0, v1, fst ? 1 : 0, setup[12], setup[13], setup[14], 1u << (setup[15] & 0xFFu),
                         1u << (setup[15] >> 8), setup[16], setup[17], (setup[7] >> 24) & 0xFu, setup[18], setup[19], setup[1]);
        }
    }
    rec[0] = setup_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    const bool fresh_batch = b.prims.empty();
    b.prims.append(rec, kPrimWords);
    // Every kStreamStep shapes of a big batch go to the tile helper at once (tiles.hpp), so its lists are mostly built when the batch ends.
    if (const std::size_t words = b.prims.size(); words % (kPrimWords * tiles::kStreamStep) == 0) {
        const std::uint32_t shapes = static_cast<std::uint32_t>(words / kPrimWords);
        if (g_stream) tiles::feed(g_stream, b.prims.data(), shapes);
        else if (tiles_to_helper() && tiles::backlog() < tiles::kMaxBacklog) g_stream = tiles::open(b.prims.data(), shapes);
    }
    if (g_exact.pending_valid || g_exact.state == 1) exact_follow(rec, setup);  // it does nothing else (most shapes: a call saved)
    if (g_live && b.route == 1) hw::live_shape(cache.look, setup, rec, fresh_batch);  // the card's checks start now
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) {
        g_why = kWhySize;
        emit_all();
    }
}

void image_begin(const State &s) {
    flush_image();
    paste_if_due();
    Image &im = g_image;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    im = Image{};
    im.dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    im.dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    im.dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    im.dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    im.dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    im.rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    im.total = im.rrw * (static_cast<std::uint32_t>(reg >> 32) & 0xFFFu);
    im.bpp = bits_per_pixel(im.dpsm);
    im.id = ++g_image_ids ? g_image_ids : ++g_image_ids;
    im.active = im.total != 0;
    paste_watch_begin();
    if (stat::g_on && im.active) stat::upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), im.rrw, im.total / im.rrw, static_cast<std::uint64_t>(im.total) * im.bpp / 8);
}

void image_data(const std::uint8_t *data, std::size_t bytes) {
    Image &im = g_image;
    if (!im.active) return;
    paste_watch_data(data, bytes);
    if (im.pending.empty() && !im.lead_bits) {
        const std::uint64_t used = queue_upload(data, bytes, 0);
        const std::size_t whole = static_cast<std::size_t>(used / 8);
        if (im.done < im.total && whole < bytes) im.pending.assign(data + whole, data + bytes);
        im.lead_bits = static_cast<std::uint32_t>(used % 8);
        finish_image_if_done();
        return;
    }
    im.pending.insert(im.pending.end(), data, data + bytes);
}

void local_copy(const State &s) {
    paste_if_due();
    g_why = kWhyCopy;
    flush_all();
    g_why = kWhyFlush;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return;
    if (g_live) {  // the copy reads the source rectangle and overwrites the destination rectangle
        const int sx = static_cast<int>(pos) & 0x7FF, sy = static_cast<int>(pos >> 16) & 0x7FF, dx = static_cast<int>(pos >> 32) & 0x7FF, dy = static_cast<int>(pos >> 48) & 0x7FF;
        const Range from = pages(static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu, sx, sy, sx + static_cast<int>(w) - 1, sy + static_cast<int>(h) - 1);
        const Range to = pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, dx, dy, dx + static_cast<int>(w) - 1, dy + static_cast<int>(h) - 1);
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        hw::live_reader(from.lo, from.hi);
        hw::live_writer(to.lo, to.hi);
        hw::pal_write(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, dx, dy, dx + static_cast<int>(w) - 1, dy + static_cast<int>(h) - 1);
    }
    if (hwcache::g_on)
        hwcache::write_region(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                              static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                              (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1, hwcache::kCopy);
    if (stat::g_on) stat::local_copy(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                     static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, w, h);
    g_mark_source = "a local copy";
    mark_rendered(pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                        static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                        (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1));
    g_mark_source = "a draw";
    mark_high(pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                    static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                    (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1),
              static_cast<std::uint32_t>(buf >> 56) & 0x3Fu);
    if (g_dec_on)
        stamp_pages(pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                          static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                          (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1),
                    true);
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu,
                                            static_cast<std::uint32_t>(pos) & 0x7FFu, static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write = push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                             static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h,
                                             static_cast<std::uint32_t>(pos >> 59) & 3u});
    dispatch_linear(kCopyRead, w * h * g_scale * g_scale, read);
    dispatch_linear(kCopyWrite, w * h * g_scale * g_scale, write);
}

void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    flush_image();
    if (g_clut_loads + 2 >= kClutSlots) {
        emit_all();
        submit();
    }
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = (static_cast<std::uint32_t>(tex0 >> 51) & 0xFu) == 0 ? PSMCT32 : static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t next = (g_clut_slot + 1) % kClutSlots;
    const std::uint32_t tc = static_cast<std::uint32_t>(texclut);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t cbw = tc & 0x3Fu, cou = (tc >> 6) & 0x3Fu, cov = (tc >> 12) & 0x3FFu;
    if (stat::g_on) stat::clut_load();
    PreOp op;
    op.clut = true;
    const std::uint32_t rec[10] = {g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov};
    std::memcpy(op.rec, rec, sizeof rec);
    {  // word 10: the slot entries the load writes, for load_clut in gs.wgsl (clut_entry): the first, and how many from there (wrapping at 512)
        const bool eight = rec[6] != 0;
        const std::uint32_t csa = rec[5], start = csm ? (csa * 16u) & 511u : eight ? 0u : (csa & 15u) * 16u;
        op.rec[10] = start | (eight ? 256u : 16u) << 16;
    }
    op.range = csm ? region(cbp, cbw, cpsm, static_cast<int>(cou * 16), static_cast<int>(cov), static_cast<int>(cou * 16 + 255), static_cast<int>(cov))
                   : region(cbp, 1, cpsm, 0, 0, 15, 15);
    queue_pre(op);
    if ((g_tex_dump_enabled || g_tex_overrides_enabled) && !g_swizzle.empty() && g_state_vram_1x.size() >= kMemorySize) {
        if (g_dump_clut.size() < kClutSlots) g_dump_clut.assign(kClutSlots, {});
        g_dump_clut[next] = g_dump_clut[g_clut_slot];
        std::uint32_t f[5];
        fmt_words(cpsm, cbp, csm ? cbw : 1u, f);
        const bool eight = rec[6] != 0;
        const std::uint32_t csa = rec[5], start = csm ? (csa * 16u) & 511u : eight ? 0u : (csa & 15u) * 16u;
        const std::uint32_t count = eight ? 256u : 16u;
        for (std::uint32_t k = 0; k < count; ++k) {
            std::uint32_t x = 0, y = 0;
            if (csm) {
                x = cou * 16u + k;
                y = cov;
            } else if (eight) {
                const std::uint32_t j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
                x = j & 15u;
                y = j >> 4u;
            } else {
                x = k & 7u;
                y = k >> 3u;
            }
            g_dump_clut[next][(start + k) & 511u] = read_pixel_1x(f, x, y);
        }
    }
    if (g_dec_on) id_clut(op.rec);
    if (g_live) hw::pal_clut(g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, psm == PSMT8 || psm == PSMT8H);  // after queue_pre (a pending batch that overwrites the palette was flushed by it)
    if (hwcache::g_on) hwcache::clut_load(g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov);
    g_clut_slot = next;
    ++g_clut_loads;
}

void texflush() { ++g_texflushes; }

void flush() {
    if (g_mode == Mode::off) return;
    paste_if_due();
    flush_all();
    submit();
    wt::frame();
    if (stat::g_on) stat::frame_end();
    dec_stat_frame();
    poll_tex_overrides_frame();
    if (hwcache::g_on && hwcache::counting()) {
        if (hwcache::verify_on()) {
            static std::vector<std::uint8_t> memory(kMemorySize);
            download(memory.data(), 0, kMemorySize);
            hwcache::verify(memory.data());
        }
        hwcache::frame_end();
    }
    if (g_batch_log) {
        std::uint32_t runs = 0, prims = 0;
        for (int w = 0; w < kWhys; ++w) runs += g_why_runs[w], prims += g_why_prims[w];
        if (runs) {
            std::fprintf(stderr, "[batch] frame %llu: %u runs, %u shapes, ended by:", static_cast<unsigned long long>(frame_count()), runs, prims);
            for (int w = 0; w < kWhys; ++w)
                if (g_why_runs[w]) std::fprintf(stderr, " %s %u (%u shapes)", kWhyName[w], g_why_runs[w], g_why_prims[w]);
            std::fprintf(stderr, "; word test: %u asked, %u joined, %u real overlaps, %u not possible, processor time %.3f ms (asking %.3f, following %.3f)", g_exact.tests, g_exact.merged, g_exact.hazards, g_exact.refused, static_cast<double>(g_exact.ns[0] + g_exact.ns[1]) / 1e6, static_cast<double>(g_exact.ns[0]) / 1e6, static_cast<double>(g_exact.ns[1]) / 1e6);
            std::fprintf(stderr, "\n");
        }
        for (int w = 0; w < kWhys; ++w) g_why_runs[w] = g_why_prims[w] = 0;
        g_exact.tests = g_exact.merged = g_exact.hazards = g_exact.refused = 0;
        g_exact.ns[0] = g_exact.ns[1] = 0;
    }
    if (!g_bench.configured || g_bench.done) return;
    ++g_vblanks;
    if (g_bench.capturing) bench_run();
    else if (g_vblanks + 1 == g_bench.vblank) bench_start();
}

void wait_idle() {
    flush_all();
    submit();
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

struct PendingDownload {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint8_t *memory = nullptr;
    std::uint32_t offset = 0, bytes = 0, serial = 0;
    bool busy = false, ready = false;
} g_pending;

void collect_download() {
    if (!g_pending.busy || !g_pending.ready) return;
    const void *mapped = wgpuBufferGetConstMappedRange(g_pending.buffer, 0, g_pending.bytes);
    if (mapped) std::memcpy(g_pending.memory + g_pending.offset, mapped, g_pending.bytes);
    wgpuBufferUnmap(g_pending.buffer);
    g_pending.busy = g_pending.ready = false;
}

bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    collect_download();
    if (g_pending.busy) return false;
    if (g_pending.capacity < bytes) {
        if (g_pending.buffer) wgpuBufferRelease(g_pending.buffer);
        g_pending.capacity = bytes;
        g_pending.buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    post::drain();
    wt::Scope s(wt::kCopy);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_scale == 1 ? g_vram : g_scratch, offset, g_pending.buffer, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_pending.memory = memory;
    g_pending.offset = offset;
    g_pending.bytes = bytes;
    g_pending.serial = serial;
    g_pending.busy = true;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        if (status == WGPUMapAsyncStatus_Success) g_pending.ready = true;
        else g_pending.busy = false;
    };
    wgpuBufferMapAsync(g_pending.buffer, WGPUMapMode_Read, 0, bytes, cb);
    return true;
}

bool finish_download(std::uint32_t serial) {
    if (!g_pending.busy || g_pending.serial != serial) return false;
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    wt::Scope s(wt::kWait);
    while (g_pending.busy && !g_pending.ready) pump();
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count())) std::fprintf(stderr, "[readback] async frame %llu serial %u bytes %u: wait %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), serial, g_pending.bytes,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    const bool done = g_pending.ready;
    collect_download();
    return done;
}

void download(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes) {
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale == 1) {
        submit();
        read_back(g_vram, bytes, memory + offset, offset);
        return;
    }
    dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    read_back(g_scratch, bytes, memory + offset, offset);
}

// The depth round trip: a copy of graphics memory taken where a depth download stands in the drawing order,
// every sample of every pixel, put back when the same bytes come back by an upload, so the game need not wait for the download.
namespace {
struct TripCopy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint32_t scale = 1;  // the internal scale it was taken at (the quick menu can change it between a save and a read)
    bool drawn = true;        // the pages saved held something the GS drew (else uploads: all samples alike)
} g_trip[kTripSlots];

void copy_buffer(WGPUBuffer from, std::uint64_t from_offset, WGPUBuffer to, std::uint64_t to_offset, std::uint64_t bytes) {
    flush_all();
    submit();
    post::drain();
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, from, from_offset, to, to_offset, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
}
}

bool trip_supported() { return g_mode == Mode::primary && g_device && !g_live && !hwcache::g_on; }

// A picture the game reads back and uploads again later. Upscaled, a download gives the console-size picture (sample 0 of each pixel),
// so an upload of it is console size too. Final Fantasy X reads the frame back when it pauses, 32 rows at a time (13 reads of 512 x 32),
// and in every frame of the pause uploads those pieces again and draws each one at half brightness behind the menu: the paused picture
// was the 512 x 416 one, soft or blocky at 4x. Now every download of a colour picture keeps all the samples of its rectangle
// (capture_download, the last kCaptures of them), an upload of the same width and pixel size is followed (paste_watch_*), and when its
// pixels are rows of a kept picture, those rows go back with all their samples once the upload is in (paste_if_due, before the next draw
// or transfer). An upload of anything else is left as it is.
namespace {
struct Capture {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0, serial = 0;
    std::uint32_t scale = 0, bits = 0, w = 0, h = 0;
    bool valid = false, read = false;
    bool drawn = true;                                               // the pages read held something the GS drew (else uploads: all samples alike)
    std::vector<std::uint32_t> pixels;                               // sample 0 of each pixel (what the download gave), masked to its bits
    std::unordered_multimap<std::uint64_t, std::uint32_t> rows;      // row_hash of a row of pixels -> the row
};
constexpr std::size_t kCaptures = 48;
Capture g_captures[kCaptures];
std::uint64_t g_capture_serial = 0;
std::uint32_t g_pasted = 0, g_missed = 0;

struct Paste {
    bool watching = false, due = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, w = 0, h = 0, bits = 0;
    std::size_t next_capture = kCaptures;  // where the last piece came from: the next one is likely the capture after it
    std::vector<std::uint8_t> bytes;
} g_paste;

void captures_clear() {
    for (Capture &c : g_captures) c.valid = false;
    g_paste.due = g_paste.watching = false;
    g_paste.next_capture = kCaptures;
}

std::uint32_t pixel_mask(std::uint32_t bits) { return bits >= 32 ? 0xFFFFFFFFu : (1u << bits) - 1u; }

std::uint64_t row_hash(const std::uint32_t *p, std::uint32_t w) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::uint32_t i = 0; i < w; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

bool capture_fits(const Capture &c, std::uint32_t bits, std::uint32_t w, std::uint32_t h) {
    return c.valid && c.buffer && c.scale == g_scale && c.bits == bits && c.w == w && h <= c.h;
}

void paste_watch_begin() {
    const Image &im = g_image;
    Paste &p = g_paste;
    p.watching = false;
    if (!im.active || !im.rrw || im.total % im.rrw) return;
    const std::uint32_t h = im.total / im.rrw;
    bool any = false;
    for (const Capture &c : g_captures) any = any || capture_fits(c, im.bpp, im.rrw, h);
    if (!any) return;
    p.watching = true;
    p.dbp = im.dbp, p.dbw = im.dbw, p.dpsm = im.dpsm, p.dsax = im.dsax, p.dsay = im.dsay, p.w = im.rrw, p.h = h, p.bits = im.bpp;
    p.bytes.clear();
    p.bytes.reserve(static_cast<std::size_t>(im.total) * im.bpp / 8);
}

void paste_watch_data(const std::uint8_t *data, std::size_t bytes) {
    Paste &p = g_paste;
    if (!p.watching) return;
    const std::size_t want = static_cast<std::size_t>(p.w) * p.h * p.bits / 8;
    p.bytes.insert(p.bytes.end(), data, data + std::min(bytes, want - std::min(want, p.bytes.size())));
}

void paste_watch_end() {
    Paste &p = g_paste;
    if (!p.watching) return;
    p.watching = false;
    p.due = p.bytes.size() == static_cast<std::size_t>(p.w) * p.h * p.bits / 8;
}

void capture_read(Capture &c) {  // the kept picture at console size, once: what the game got from the download
    const std::uint32_t n = c.scale * c.scale, mask = pixel_mask(c.bits);
    flush_all();
    submit();
    std::vector<std::uint32_t> all(static_cast<std::size_t>(c.w) * c.h * n);
    read_back(c.buffer, all.size() * 4, all.data());
    c.pixels.resize(static_cast<std::size_t>(c.w) * c.h);
    for (std::size_t i = 0; i < c.pixels.size(); ++i) c.pixels[i] = all[i * n] & mask;
    c.rows.clear();
    for (std::uint32_t y = 0; y < c.h; ++y) c.rows.emplace(row_hash(&c.pixels[static_cast<std::size_t>(y) * c.w], c.w), y);
    c.read = true;
}

void paste_if_due() {
    Paste &p = g_paste;
    if (!p.due) return;
    p.due = false;
    const std::uint32_t n = g_scale * g_scale, mask = pixel_mask(p.bits);
    std::vector<std::uint32_t> up(static_cast<std::size_t>(p.w) * p.h);
    const std::uint32_t step = p.bits / 8;
    for (std::size_t i = 0; i < up.size(); ++i) {
        std::uint32_t v = 0;
        std::memcpy(&v, p.bytes.data() + i * step, step);
        up[i] = v & mask;
    }
    const std::uint64_t first = row_hash(up.data(), p.w);
    const auto find = [&](Capture &c) -> std::uint32_t {
        if (!capture_fits(c, p.bits, p.w, p.h)) return UINT32_MAX;
        if (!c.read) capture_read(c);
        const auto [from, to] = c.rows.equal_range(first);
        for (auto it = from; it != to; ++it)
            if (it->second + p.h <= c.h && std::memcmp(&c.pixels[static_cast<std::size_t>(it->second) * c.w], up.data(), up.size() * 4) == 0)
                return it->second;
        return UINT32_MAX;
    };
    // the pieces come back in the order they were read: try the capture after the last one first, then the newest ones first
    std::size_t at = kCaptures;
    std::uint32_t row = UINT32_MAX;
    if (p.next_capture < kCaptures && (row = find(g_captures[p.next_capture])) != UINT32_MAX) at = p.next_capture;
    while (at == kCaptures) {
        std::size_t best = kCaptures;
        std::uint32_t best_row = UINT32_MAX;
        for (std::size_t i = 0; i < kCaptures; ++i) {
            Capture &c = g_captures[i];
            if (!capture_fits(c, p.bits, p.w, p.h) || (best < kCaptures && g_captures[best].serial > c.serial)) continue;
            const std::uint32_t r = find(c);
            if (r != UINT32_MAX) best = i, best_row = r;
        }
        if (best == kCaptures) break;
        at = best, row = best_row;
    }
    if (at == kCaptures) {
        if (++g_missed <= 3)
            std::fprintf(stderr, "[gpu] a picture uploaded after a read back (%ux%u at frame %llu) is none of the read ones: it stays at the console's size\n", p.w, p.h,
                         static_cast<unsigned long long>(frame_count()));
        return;
    }
    Capture &c = g_captures[at];
    // the next piece: the rest of this capture, else the capture read just after it
    p.next_capture = kCaptures;
    if (row + p.h < c.h) p.next_capture = at;
    else
        for (std::size_t i = 0; i < kCaptures; ++i)
            if (g_captures[i].valid && g_captures[i].serial == c.serial + 1) p.next_capture = i;
    const std::uint64_t bytes = static_cast<std::uint64_t>(p.w) * p.h * n * 4;
    copy_buffer(c.buffer, static_cast<std::uint64_t>(row) * c.w * n * 4, g_scratch, 0, bytes);
    const std::uint32_t write = push_params({p.dbp, p.dbw, p.dpsm, p.dsax, p.dsay, p.w, p.h, 0u});
    dispatch_linear(kCopyWrite, p.w * p.h * n, write);
    // the caches as after a local copy: the rows hold a picture with all its samples now. When what was read back had been uploaded
    // (textures the game keeps in the EE while it uses their memory, as FFX does around the name screen), it is as after an upload:
    // counted drawn, the textures there lost their HD replacements for the rest of the session (2026-12-13)
    const Range r = pages(p.dbp, p.dbw, p.dpsm, static_cast<int>(p.dsax), static_cast<int>(p.dsay), static_cast<int>(p.dsax + p.w - 1), static_cast<int>(p.dsay + p.h - 1));
    if (c.drawn) {
        g_mark_source = "a picture read back and uploaded again (paste)";
        mark_rendered(r);
        g_mark_source = "a draw";
        mark_high(r, p.dpsm);
    } else {
        for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_rendered[(at >> 13) & 511u] = false, g_uploaded[(at >> 13) & 511u] = true;
        upload_high(r, p.dpsm);
    }
    if (g_dec_on) stamp_pages(r, c.drawn);
    if (++g_pasted == 1) std::fprintf(stderr, "[gpu] a picture read back by the game came back by an upload: it is put back with all its samples (%ux%u, %u x)\n", p.w, p.h, g_scale);
}
}  // namespace

void capture_download(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg) {
    paste_if_due();  // a piece uploaded before this download goes back first
    g_paste.due = g_paste.watching = false;
    if (g_scale <= 1 || !trip_supported() || !g_scratch) return;
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t x = static_cast<std::uint32_t>(pos) & 0x7FFu, y = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    const std::uint32_t bits = bits_per_pixel(spsm);
    // a colour picture, or a piece of one, big enough to be one (a depth buffer has its own round trip; small reads are counters and tests)
    if ((spsm != PSMCT32 && spsm != PSMCT24 && spsm != PSMCT16 && spsm != PSMCT16S) || w < 64 || h < 8 || w * h < 8192 || x + w > 2048 || y + h > 2048) return;
    const std::uint64_t words = static_cast<std::uint64_t>(w) * h * g_scale * g_scale;
    if (words > g_copy_words) return;
    // the oldest kept picture makes room (a free one first)
    Capture *slot = &g_captures[0];
    for (Capture &c : g_captures)
        if (!c.valid ? slot->valid || c.capacity > slot->capacity : slot->valid && c.serial < slot->serial) slot = &c;
    Capture &c = *slot;
    c.valid = false;
    if (c.capacity < words * 4) {
        if (c.buffer) wgpuBufferRelease(c.buffer);
        c.buffer = make_buffer(words * 4, WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
        c.capacity = words * 4;
    }
    flush_all();
    dispatch_linear(kCopyRead, static_cast<std::uint32_t>(words), push_params({sbp, sbw, spsm, x, y, w, h}));
    copy_buffer(g_scratch, 0, c.buffer, 0, words * 4);
    c.scale = g_scale, c.bits = bits, c.w = w, c.h = h;
    c.valid = true, c.read = false;
    c.drawn = rendered(pages(sbp, sbw, spsm, static_cast<int>(x), static_cast<int>(y), static_cast<int>(x + w - 1), static_cast<int>(y + h - 1)));
    c.serial = ++g_capture_serial;
}

void trip_save(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes) {
    TripCopy &t = g_trip[slot % kTripSlots];
    const std::uint64_t size = static_cast<std::uint64_t>(bytes) * g_scale * g_scale;
    if (t.capacity < size) {
        if (t.buffer) wgpuBufferRelease(t.buffer);
        t.buffer = make_buffer(size, WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
        t.capacity = size;
    }
    t.scale = g_scale;
    t.drawn = rendered(Range{offset, static_cast<std::uint64_t>(offset) + bytes});
    copy_buffer(g_vram, static_cast<std::uint64_t>(offset) * g_scale * g_scale, t.buffer, 0, size);
}

bool trip_restore(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes) {
    TripCopy &t = g_trip[slot % kTripSlots];
    Image &im = g_image;
    const std::uint64_t size = static_cast<std::uint64_t>(bytes) * g_scale * g_scale;
    if (!t.buffer || t.scale != g_scale || t.capacity < size || !im.active || im.done || im.lead_bits || !im.pending.empty()) return false;
    im.active = false;  // the upload this stands for is done, all of it
    copy_buffer(t.buffer, 0, g_vram, static_cast<std::uint64_t>(offset) * g_scale * g_scale, size);
    // the caches as after a write: at 1x as after the upload (its samples are all one), scaled as after a local copy (they may differ);
    // what had been uploaded comes back as uploaded (else the textures there lost their HD replacements: as the paste, 2026-12-13)
    const Range r{offset, static_cast<std::uint64_t>(offset) + bytes};
    if (g_scale == 1 || !t.drawn)
        for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_rendered[(at >> 13) & 511u] = false;
    else g_mark_source = "a depth round trip (trip_restore)", mark_rendered(r), g_mark_source = "a draw";
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_uploaded[(at >> 13) & 511u] = true;  // it stands for an upload
    upload_high(r, im.dpsm);
    if (g_dec_on) stamp_pages(r, g_scale != 1 && t.drawn);
    return true;
}

void trip_read(std::uint32_t slot, std::uint32_t bytes, std::uint8_t *out) {
    TripCopy &t = g_trip[slot % kTripSlots];
    const std::uint32_t samples = t.scale * t.scale;
    std::vector<std::uint32_t> all(static_cast<std::size_t>(bytes / 4) * samples);
    if (!t.buffer || t.capacity < all.size() * 4) {
        std::memset(out, 0, bytes);
        return;
    }
    flush_all();
    submit();
    read_back(t.buffer, all.size() * 4, all.data());
    for (std::size_t w = 0; w < bytes / 4; ++w) std::memcpy(out + w * 4, &all[w * samples], 4);  // sample 0, as kResolve gives a download
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    flush_all();
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(0, kMemorySize);  // states are the judge: everything the card holds goes back first
    submit();
    scale = g_scale;
    vram.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    wait_idle();
    captures_clear();  // the pictures kept from before the state are not in its memory
    ++g_picture_epoch;
    if (stat::g_on) stat::state_loaded();
    if (hwcache::g_on) hwcache::state_loaded();
    dec_reset();  // memory and palette are new: nothing kept is valid
    const std::size_t words = kMemorySize / 4;
    const std::uint32_t from = scale * scale, to = g_scale * g_scale;
    if ((g_tex_overrides_enabled || g_tex_dump_enabled) && from > 0 && vram.size() >= words * from) {
        std::memset(g_dbp_tex_key, 0, sizeof g_dbp_tex_key);
        g_ident_tex_key.clear();
        g_state_vram_1x.resize(kMemorySize);
        for (std::size_t w = 0; w < words; ++w) {
            const std::uint32_t word = vram[w * from];
            std::memcpy(&g_state_vram_1x[w * 4], &word, 4);
        }
    }
    if ((g_tex_dump_enabled || g_tex_overrides_enabled) && clut.size() >= kClutEntries) {
        if (g_dump_clut.size() < kClutSlots) g_dump_clut.assign(kClutSlots, {});
        std::memcpy(g_dump_clut[g_clut_slot].data(), clut.data(), kClutEntries * 4);
    }
    // A page counts as drawn by the GS when its samples differ within a texel; one that is the same in all of them was uploaded (or
    // is flat, which reads the same either way).
    std::fill(std::begin(g_rendered), std::end(g_rendered), false);
    if (from == to && to > 1 && vram.size() == words * to)
        for (std::size_t page = 0; page < 512; ++page)
            for (std::size_t w = page * 2048; w < (page + 1) * 2048 && !g_rendered[page]; ++w)
                for (std::uint32_t k = 1; k < to; ++k)
                    if (vram[w * to + k] != vram[w * to]) {
                        g_rendered[page] = true;
                        break;
                    }
    for (std::size_t page = 0; page < 512; ++page) g_uploaded[page] = !g_rendered[page];  // flat: as uploaded
    std::fill(std::begin(g_high_flat), std::end(g_high_flat), true);
    if (from == to && to > 1 && vram.size() == words * to)
        for (std::size_t page = 0; page < 512; ++page)
            for (std::size_t w = page * 2048; w < (page + 1) * 2048 && g_high_flat[page]; ++w)
                for (std::uint32_t k = 1; k < to; ++k)
                    if ((vram[w * to + k] >> 24) != (vram[w * to] >> 24)) {
                        g_high_flat[page] = false;
                        break;
                    }
    if (from == to && vram.size() == words * to) {
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
    } else {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    }
    if (clut.size() >= kClutEntries) wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
    if (g_live) hw::pal_state(from == to && to == 1 && vram.size() == words ? vram.data() : nullptr, vram.size());
    if (g_live) hw::live_state_loaded();  // memory is the truth: the card's pictures are dropped, nothing is written back
    wait_idle();
}

void stats() {
    if (g_mode == Mode::off) return;
    if (g_live) hw::live_stats();
    if (tiles::owner()) finish_tiles(true);  // the lists of the batches that were flushed but not submitted yet count in the fingerprint below; not from the emulation thread,
                                             // which calls this at the end of a run while the window thread may still be placing jobs (a crash at the end, 2026-11-11)
    tiles::report();
    stat::report();
    hwcache::report();
    if (g_readbacks || g_pasted || g_missed)
        std::fprintf(stderr, "[gpu] read back for the game: %llu times, %.0f ms in all (longest %.1f ms); pictures read back and uploaded again: %u put back with all their samples, %u not found among the read ones\n",
                     static_cast<unsigned long long>(g_readbacks), g_readback_ms, g_readback_worst, g_pasted, g_missed);
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
    if (g_uploads_skipped) std::fprintf(stderr, "[gpu] uploads left out (their bytes were in place already): %llu\n", static_cast<unsigned long long>(g_uploads_skipped));
    if (g_override_rounds || g_override_refused)
        std::fprintf(stderr, "[gpu] HD space: came round %llu times, %llu pictures let go there, %llu times no room the pending picture did not use\n",
                     static_cast<unsigned long long>(g_override_rounds), static_cast<unsigned long long>(g_override_let_go), static_cast<unsigned long long>(g_override_refused));
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel; %llu shapes without them (level 0 and MMAG's filter at every pixel)\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes), static_cast<unsigned long long>(g_trimmed_shapes));
}

bool g_surface_opaque = false;  // the surface offers WGPUCompositeAlphaMode_Opaque (configure_surface)
void configure_surface() {
    post::drain();  // no present of the old swap chain may be in flight
    ++g_picture_epoch;
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    // opaque when the surface offers it: the picture's alpha is never meant to let the desktop show through the window
    config.alphaMode = g_surface_opaque ? WGPUCompositeAlphaMode_Opaque : WGPUCompositeAlphaMode_Auto;
#ifndef __EMSCRIPTEN__
    WGPUSurfaceConfigurationExtras extras = {};
    if (g_frame_latency) {
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_SurfaceConfigurationExtras);
        extras.desiredMaximumFrameLatency = g_frame_latency;
        config.nextInChain = &extras.chain;
    }
#endif
    wgpuSurfaceConfigure(g_surface, &config);
}

const char *present_mode_name(WGPUPresentMode mode) {
    switch (mode) {
    case WGPUPresentMode_Fifo: return "Fifo";
    case WGPUPresentMode_FifoRelaxed: return "FifoRelaxed";
    case WGPUPresentMode_Immediate: return "Immediate";
    case WGPUPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) return false;
    post::drain();
    WGPUSurfaceDescriptor sd = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = view(target.selector ? target.selector : "#canvas");
    sd.nextInChain = &canvas.chain;
#elif defined(_WIN32)
    WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    if (target.kind != SurfaceTarget::Win32) return false;
    hwnd.hinstance = target.display;
    hwnd.hwnd = target.surface;
    sd.nextInChain = &hwnd.chain;
#elif defined(__APPLE__)
    if (target.kind != SurfaceTarget::Metal || !target.surface) return false;
    WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
    metal.layer = target.surface;
    sd.nextInChain = &metal.chain;
#else
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    if (target.kind == SurfaceTarget::X11) {
        xlib.display = target.display;
        xlib.window = target.window;
        sd.nextInChain = &xlib.chain;
    } else if (target.kind == SurfaceTarget::Wayland) {
        wayland.display = target.display;
        wayland.surface = target.surface;
        sd.nextInChain = &wayland.chain;
    } else {
        return false;
    }
#endif
    g_surface = wgpuInstanceCreateSurface(g_instance, &sd);
    if (!g_surface) return false;
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(g_surface, g_adapter, &caps) != WGPUStatus_Success || !caps.formatCount) {
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_opaque = false;
    for (std::size_t i = 0; i < caps.alphaModeCount; ++i)
        if (caps.alphaModes[i] == WGPUCompositeAlphaMode_Opaque) g_surface_opaque = true;
    std::fprintf(stderr, "[gpu] window alpha: %s (%zu modes offered, first %d)\n", g_surface_opaque ? "opaque" : "auto", static_cast<std::size_t>(caps.alphaModeCount),
                 caps.alphaModeCount ? static_cast<int>(caps.alphaModes[0]) : -1);
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_mode = WGPUPresentMode_Fifo;
    for (const WGPUPresentMode wanted : {WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox})
        for (std::size_t i = 0; i < caps.presentModeCount; ++i)
            if (caps.presentModes[i] == wanted) g_present_mode = wanted;
    // With the speed limit off (PS2_NO_LIMIT, a measuring run) on Direct3D 12, Mailbox makes the window thread wait for the screen's refresh
    // when our window is in front; Immediate does not. Normal play keeps Mailbox. PS2_PRESENT_MODE below still wins.
    if (g_dx12_compiler) {
        const std::string no_limit = os::env("PS2_NO_LIMIT");
        if (!no_limit.empty() && no_limit != "0")
            for (std::size_t i = 0; i < caps.presentModeCount; ++i)
                if (caps.presentModes[i] == WGPUPresentMode_Immediate) g_present_mode = WGPUPresentMode_Immediate;
    }
    // PS2_PRESENT_MODE=fifo, relaxed, mailbox or immediate asks for one mode (when the surface offers it); PS2_FRAME_LATENCY=1..8 sets how many
    // pictures the swap chain keeps in flight. Both are for experiments (docs/speed.md); the log line below says what is used.
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const WGPUPresentMode asked = want == "fifo" ? WGPUPresentMode_Fifo : want == "relaxed" ? WGPUPresentMode_FifoRelaxed : want == "mailbox" ? WGPUPresentMode_Mailbox : want == "immediate" ? WGPUPresentMode_Immediate : WGPUPresentMode_Undefined;
        bool offered = false;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) offered |= caps.presentModes[i] == asked;
        if (offered) g_present_mode = asked;
        else std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s is not fifo, relaxed, mailbox or immediate, or this surface does not offer it: ignored\n", want.c_str());
    }
    if (const int latency = std::atoi(os::env("PS2_FRAME_LATENCY").c_str()); latency >= 1 && latency <= 8) g_frame_latency = static_cast<std::uint32_t>(latency);
    {
        std::string offers;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) offers += std::string(i ? ", " : "") + present_mode_name(caps.presentModes[i]);
        std::fprintf(stderr, "[gpu] presenting with %s (the surface offers %s), frame latency %s\n", present_mode_name(g_present_mode), offers.c_str(),
                     g_frame_latency ? std::to_string(g_frame_latency).c_str() : "default");
    }
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();

    // PS2_BLIT_SHADER=<file>: the present pass from this WGSL text instead of the built-in blit.wgsl (measuring aid, as PS2_GS_SHADER)
    std::string blit_text;
    if (const std::string path = os::env("PS2_BLIT_SHADER"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "rb")) {
            char buffer[65536];
            for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) blit_text.append(buffer, n);
            std::fclose(f);
        }
        std::fprintf(stderr, "[gpu] blit shader from %s (%zu bytes)\n", path.c_str(), blit_text.size());
    }
    // (without wgpu's run-time checks, wgpuDeviceCreateShaderModuleTrusted, the present pass took the same time on an Intel laptop)
    const auto make_module = [&](WGPUStringView code) {
        WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
        source.code = code;
        WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &source.chain;
        return wgpuDeviceCreateShaderModule(g_device, &md);
    };
    WGPUShaderModule module = make_module(blit_text.empty() ? view(kBlitShader) : WGPUStringView{blit_text.data(), blit_text.size()});
    WGPUBindGroupLayoutEntry le[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    le[2].binding = 2;  // SMAA's results (smaa_view)
    le[2].visibility = WGPUShaderStage_Fragment;
    le[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3;
    ld.entries = le;
    WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    if (g_blit_layout) wgpuBindGroupLayoutRelease(g_blit_layout);
    g_blit_layout = layout;
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_blit = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    {
        const std::string_view text = blit_text.empty() ? std::string_view(kBlitShader) : std::string_view(blit_text);
        smaa::make_pipelines(module, text.find("fn smaa_blend") != std::string_view::npos);
    }
    wgpuShaderModuleRelease(module);
    if (const std::string path = os::env("PS2_BLIT_CHECK"); !path.empty() && !g_blit_ref) {
        std::string ref_text;
        if (std::FILE *f = os::open(path.c_str(), "rb")) {
            char buffer[65536];
            for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) ref_text.append(buffer, n);
            std::fclose(f);
        }
        if (!ref_text.empty()) {
            WGPUShaderModule ref = make_module(WGPUStringView{ref_text.data(), ref_text.size()});
            fragment.module = ref;
            rd.vertex.module = ref;
            g_blit_ref = wgpuDeviceCreateRenderPipeline(g_device, &rd);
            wgpuShaderModuleRelease(ref);
        }
        std::fprintf(stderr, "[gpu] blit check against %s (%zu bytes)%s\n", path.c_str(), ref_text.size(), g_blit_ref ? "" : ": not made");
    }
    wgpuPipelineLayoutRelease(pipeline_layout);
    if (!g_blit_params) g_blit_params = make_buffer(32, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    make_blit_group();
    return g_blit != nullptr;
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    if (!g_surface || (width == g_surface_width && height == g_surface_height)) return;
    g_surface_width = width;
    g_surface_height = height;
    configure_surface();
}

bool has_surface() { return g_surface != nullptr; }

// PS2_PRESENT_LOG=1: once a second, where the window thread spent its time handing pictures to the screen (milliseconds per picture).
// "acquire" is the wait for the next picture of the swap chain: it is long when the graphics chip is still busy with the earlier ones.
struct PresentLog {
    using Clock = std::chrono::steady_clock;
    bool report = std::getenv("PS2_PRESENT_LOG") != nullptr;
    bool on = report || ps2::hitch::on();  // PS2_HITCH_LOG times the steps of every picture too
    Clock::time_point since = Clock::now(), mark = since;
    double flush = 0, acquire = 0, submit = 0, present = 0;
    std::uint32_t pictures = 0, same = 0;  // `same`: pictures not presented because nothing changed (SamePicture)
    void skipped(bool yes) {
        if (yes) {
            ++same;
            picture();
        }
    }
    void lap(double &into) {
        const auto now = Clock::now();
        into += std::chrono::duration<double, std::milli>(now - mark).count();
        mark = now;
    }
    void picture() {
        if (!report) return;
        ++pictures;
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - since).count();
        if (seconds < 1.0) return;
        const double n = std::max<double>(pictures - same, 1.0);  // pictures that went to the screen
        std::fprintf(stderr, "[present] %u pictures in %.2f s (%u not presented, nothing had changed); per picture presented: flush %.2f ms, acquire %.2f ms, submit %.2f ms, present %.2f ms (%s)\n", pictures, seconds, same,
                     flush / n, acquire / n, submit / n, present / n, present_mode_name(g_present_mode));
        since = now;
        flush = acquire = submit = present = 0;
        pictures = same = 0;
    }
};

// Getting the next picture of the swap chain can block: on NVIDIA with Wayland the driver waits for the compositor to give a buffer back.
// wgpu-native (wgpu-core, FRAME_TIMEOUT_MS) waits at most 1 s inside and then answers Timeout; Outdated and Lost mean the swap chain has
// to be made again; Error means it is not configured; Occluded (Metal only) means the window is covered and nothing was acquired.
// A picture that did not come is dropped (the game goes on, the screen keeps the old picture); the swap chain is made again only for
// Outdated, Lost and Error, or after kTimeoutsBeforeReconfigure Timeouts in a row. Every problem (and every wait over kSlowMs) leaves a
// line in the log: the first 20, then every 100th.
constexpr double kSlowMs = 500.0;
constexpr unsigned kTimeoutsBeforeReconfigure = 3;

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case WGPUSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case WGPUSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case WGPUSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case WGPUSurfaceGetCurrentTextureStatus_Error: return "Error";
#ifndef __EMSCRIPTEN__
    case WGPUSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";
#endif
    default: return "unknown";
    }
}

// Notes one acquire (status and how long it took); returns true when the swap chain should be configured again.
bool note_acquire(unsigned status, double ms) {
    static unsigned problems = 0, timeouts_in_row = 0;
    const bool success = status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal || status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    timeouts_in_row = status == WGPUSurfaceGetCurrentTextureStatus_Timeout ? timeouts_in_row + 1 : 0;
    bool reconfigure = false;
    if (!success) {
        reconfigure = status != WGPUSurfaceGetCurrentTextureStatus_Timeout
#ifndef __EMSCRIPTEN__
                      && status != WGPUSurfaceGetCurrentTextureStatus_Occluded
#endif
                      ;
        if (timeouts_in_row >= kTimeoutsBeforeReconfigure) {
            reconfigure = true;
            timeouts_in_row = 0;
        }
    }
    if (!success || ms > kSlowMs) {
        if (problems < 20 || problems % 100 == 0)
            std::fprintf(stderr, "[present] getting the next screen picture: status %s after %.0f ms (problem %u)%s%s\n", acquire_status_name(status), ms, problems + 1,
                         success ? "" : ": this picture is dropped", reconfigure ? ", the swap chain is made again" : "");
        ++problems;
    }
    return reconfigure;
}

// PS2_PRESENT_FAKE=<status>:<n> (a test aid) makes every n-th picture answer with that status number (3 Timeout, 4 Outdated, 5 Lost,
// 6 Error) without asking the driver, to check the handling above. Status 0 stands still for 12 s inside the wait instead (a stuck
// driver: the watchdog must say where the window thread is) and then asks the driver as usual.
struct FakeStatus {
    unsigned status = 0, every = 0, count = 0;
    FakeStatus() {
        if (const char *t = std::getenv("PS2_PRESENT_FAKE")) std::sscanf(t, "%u:%u", &status, &every);
    }
    bool hit() { return every && ++count % every == 0; }
};

// The parameters of the display kernel (gs.wgsl): the picture of the main read circuit, where to put it in the scratch buffer, and the
// rectangle of the second read circuit that goes over it (all zero when there is none).
// The display kernel's work: the picture comes from a card target when one holds it current, else from memory (after what the card holds newer there is written back).
void push_display(const DisplaySource &src, std::uint32_t scratch_at, std::uint32_t param) {
    if (g_live) {
        const DisplayOverlay &o = src.overlay;
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        const std::uint32_t words[19] = {src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                                         o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height};
        const hw::LiveDisplay d{src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, scratch_at, src.halved, o.active};
        if (hw::live_display(d, words, 19)) return;
        const int rows = src.halved ? static_cast<int>((src.height + 1) / 2) : static_cast<int>(src.height);
        const Range r = pages(src.fbp, src.fbw, src.psm, static_cast<int>(src.dbx), static_cast<int>(src.dby), static_cast<int>(src.dbx + src.width) - 1, static_cast<int>(src.dby) + rows - 1);
        hw::live_reader(r.lo, r.hi);
        if (o.active) {
            const Range q = pages(o.fbp, o.fbw, o.psm, static_cast<int>(o.dbx), static_cast<int>(o.dby), static_cast<int>(o.dbx + o.width) - 1, static_cast<int>(o.dby + o.height) - 1);
            hw::live_reader(q.lo, q.hi);
        }
    }
    g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
}

std::uint32_t display_params(const DisplaySource &src, std::uint32_t scratch_at) {
    const DisplayOverlay &o = src.overlay;
    // the pages of the shown picture that the processor uploaded in the last 6 frames (a film at 30 pictures a second shows each twice,
    // at 25 a second in a 50 Hz game too; the clock is the GS side's own, vblank_seen: with the window the game runs a few frames ahead of it)
    static const bool smooth_uploads = os::env("PS2_SMOOTH_UPLOADS") != "0";
    std::uint32_t mask[16] = {};
    bool any = false;
    std::uint32_t shown_pages = 0, uploaded_pages = 0;
    const bool smooth = smooth_uploads && g_scale > 1;
    if (src.width && src.height) {  // the pages are counted at every scale (films in 4:3), smoothed only above 1x
        const std::uint64_t now = g_seen_frame.load(std::memory_order_relaxed) + 1;
        const int rows = src.halved ? static_cast<int>((src.height + 1) / 2) : static_cast<int>(src.height);
        const Range r = pages(src.fbp, src.fbw, src.psm, static_cast<int>(src.dbx), static_cast<int>(src.dby), static_cast<int>(src.dbx + src.width) - 1, static_cast<int>(src.dby) + rows - 1);
        for (std::uint64_t at = r.lo; at < r.hi; at += 8192) {
            const std::uint32_t page = static_cast<std::uint32_t>(at >> 13) & 511u;
            ++shown_pages;
            if (g_upload_frame[page] && g_upload_frame[page] + 6 >= now) {
                if (smooth) mask[page / 32] |= 1u << (page % 32), any = true;
                ++uploaded_pages;
            }
        }
        // a film: most of the picture comes from uploads; 4:3 stays a second after it (no flicker between the film's own pictures)
        if (shown_pages && uploaded_pages * 2 > shown_pages) g_film_until.store(now + 50, std::memory_order_relaxed);
    }
    const std::uint32_t param = push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                        o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height});
    std::array<std::uint32_t, kParamStride / 4> &record = g_param_records[param];
    record[19] = any ? 1u : 0u;
    for (int i = 0; i < 16; ++i) record[20 + i] = mask[i];
    static bool said = false;
    if (any && !said) {
        said = true;
        std::fprintf(stderr, "[gpu] a picture uploaded straight into the shown buffer (a film): shown smoothed at %ux (PS2_SMOOTH_UPLOADS=0 turns it off)\n", g_scale);
    }
    return param;
}

void vblank_seen(std::uint64_t frame) { g_seen_frame.store(frame, std::memory_order_relaxed); }

std::uint32_t scale() { return g_scale; }

void set_scale(std::uint32_t new_scale) {
    new_scale = std::clamp<std::uint32_t>(new_scale, 1u, kMaxScale);
    if (new_scale == g_scale || g_mode == Mode::off || !g_device) {
        ps2::set_video_scale(g_scale);
        return;
    }
    // the card path (PS2_GPU_HW=1) holds its own handles to the graphics memory and draws at scale 1 only, and the bench keeps a copy of it:
    // both keep the scale they started with
    if (hw::enabled() || g_live || hwcache::g_on || g_bench.configured) {
        std::fprintf(stderr, "[gpu] the resolution stays %ux: it cannot change while the card path (PS2_GPU_HW) or the bench runs\n", g_scale);
        ps2::set_video_scale(g_scale);
        return;
    }
    if (g_pending.busy) finish_download(g_pending.serial);
    std::vector<std::uint32_t> base_vram(kMemorySize / 4);
    download(reinterpret_cast<std::uint8_t *>(base_vram.data()), 0, kMemorySize);
    wait_idle();
    finish_tiles(false);
    drop_stream();
    // the depth round trip's copies stay: each knows its scale, so a read still gives the game its bytes and a put-back at the new scale is refused

    g_scale = new_scale;
    ps2::set_video_scale(g_scale);
    g_copy_words = (1u << 20) * g_scale * g_scale;
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_tile = tile_for_scale(g_scale);
    g_split = g_split_wanted && (g_tile == 4 || g_tile == 8);
    tiles::configure(static_cast<int>(g_scale), g_tile, g_strips, g_strip_ratio);
    g_strips = tiles::strips() != 0;

    if (g_vram) wgpuBufferRelease(g_vram);
    if (g_scratch) wgpuBufferRelease(g_scratch);
    if (g_readback) wgpuBufferRelease(g_readback);
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_readback = make_buffer(static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);

    rebuild_group();
    make_blit_group();
    smaa::reset_group();  // made again with the new scratch buffer at the next SMAA picture

    compile_pipelines();

    g_have_previous = false;
    write_state(base_vram, 1, {});
    if (g_last_src.width > 0 && g_last_src.height > 0 && g_blit_params) {
        const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
        const std::uint32_t param = display_params(g_last_src, current);
        push_display(g_last_src, current, param);
        const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
        const float aspect = picture_aspect(sw, sh);
        const float vw = std::min(sw, sh * aspect), vh = vw / aspect;
        const std::uint32_t blit[8] = {g_last_src.width * g_scale, g_last_src.height * g_scale, current, previous, 0u, static_cast<std::uint32_t>(vw), static_cast<std::uint32_t>(vh), ps2::video_options()};
        std::uint32_t words[16];
        fill_blit(blit, words);
        smaa::run = false;  // no present pass here: present_again runs SMAA for this picture
        smaa::last_ran = false;
        wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, words, 32);
        if (words[15]) wgpuQueueWriteBuffer(g_queue, g_smaa_params, 0, words + 8, 32);
        ++g_field;
        g_have_previous = true;
        submit();
        wait_idle();
    }
    std::fprintf(stderr, "[gpu] resolution scale switched to %ux\n", g_scale);
}

// PS2_SCALE_AT=<frame>:<scale>,... (diagnostics): the inner resolution changes at those frames, as the quick menu changed it in a
// session that is replayed (a replay of a session at another resolution can go another way after a picture the game reads back).
void scale_schedule() {
    static std::vector<std::pair<std::uint64_t, std::uint32_t>> plan = [] {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> out;
        const std::string spec = os::env("PS2_SCALE_AT");
        std::size_t at = 0;
        while (at < spec.size()) {
            const std::size_t comma = std::min(spec.find(',', at), spec.size());
            const std::string item = spec.substr(at, comma - at);
            const std::size_t colon = item.find(':');
            if (colon != std::string::npos) out.emplace_back(std::strtoull(item.c_str(), nullptr, 10), static_cast<std::uint32_t>(std::strtoul(item.c_str() + colon + 1, nullptr, 10)));
            at = comma + 1;
        }
        return out;
    }();
    static std::size_t next = 0;
    while (next < plan.size() && ps2::frames_run() >= plan[next].first) {
        std::fprintf(stderr, "[gpu] PS2_SCALE_AT: %ux from frame %llu\n", plan[next].second, static_cast<unsigned long long>(ps2::frames_run()));
        ps2::set_video_scale(plan[next].second);
        ++next;
    }
}

void apply_pending_scale() {
    scale_schedule();
    const std::uint32_t wanted = std::clamp<std::uint32_t>(ps2::video_scale(), 1u, kMaxScale);
    if (wanted != g_scale) set_scale(wanted);
}

// A picture the game has not changed since the last present (nothing drawn, uploaded or copied, the same read circuits, the same
// window and picture look) is not handed to the screen again: the screen already shows it. PS2_PRESENT_SKIP=1 turns this on, 0 off.
// At most kMaxSkipped in a row, so a window that lost its picture (a resize, a cover) gets one soon anyway.
struct SamePicture {
    bool valid = false;
    std::uint32_t key[29] = {};
    std::uint64_t work = 0;
    unsigned skipped_in_row = 0;
    std::uint64_t skipped = 0, shown = 0, checked = 0, mismatched = 0, looked = 0, hash = 0;
};
SamePicture g_same;
constexpr unsigned kMaxSkipped = 30;
constexpr bool kSkipSamePictures = true;  // the check for an unchanged picture (charger runs in Best performance, 3 pairs each, were faster in front and never slower elsewhere); PS2_PRESENT_SKIP=0 turns it off
// An unchanged picture is still shown at every refresh (the last blit again, its fields as they were: the temporal anti-aliasing and
// the deinterlacing give the same picture), so the window shows the console's rate: 50 a second for a PAL game at 50 Hz, 60 at 60 Hz,
// as PCSX2 does and as frame counters such as RTSS count it, with an even pace on a screen of a fixed rate. The game still makes its own
// number of new pictures (FFX: 25 or 30). PS2_PRESENT_SKIP=1: an unchanged picture is not shown again (the window shows only new ones).
constexpr bool kPresentEveryRefresh = true;

std::uint64_t picture_work() {  // everything given to the chip that is not the display step itself
    std::uint64_t total = g_commands.size();
    for (int k = 0; k < kPipelines; ++k)
        if (k != kDisplay) total += g_dispatches[k];
    return total;
}

void picture_key(const DisplaySource &src, std::uint32_t (&key)[29]) {
    const DisplayOverlay &o = src.overlay;
    const std::uint32_t words[29] = {src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby,
                                     static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height, g_surface_width, g_surface_height,
                                     (g_options.widescreen ? 1u : 0u) | (g_options.stretch ? 2u : 0u), ps2::video_options(), g_scale, g_overlay.on ? 1u : 0u, g_overlay.x, g_overlay.y, g_overlay.width, g_overlay.height, g_picture_epoch};
    std::memcpy(key, words, sizeof words);
}

bool present(const DisplaySource &src) {
    if (!g_surface) return false;
    g_last_src = src;
    apply_pending_scale();
    static PresentLog log;
    const double flush0 = log.flush, acquire0 = log.acquire, submit0 = log.submit, present0 = log.present;
    if (log.on) log.mark = PresentLog::Clock::now();
    flush_all();
    if (log.on) log.lap(log.flush);
    {   // Game speed above 1x: the game makes 100 to 200 pictures a second, the screen shows at most one every 1/50 s (2026-12-18: at 4x
        // the drawing thread spent its time scaling and smoothing pictures nobody could see, 66 fps instead of 4x)
        using C = std::chrono::steady_clock;
        static C::time_point shown{};
        const C::time_point now = C::now();
        if (!g_fast.load(std::memory_order_relaxed)) shown = C::time_point{};
        else if (shown != C::time_point{} && now - shown < std::chrono::microseconds(19500)) {
            log.skipped(true);
            return true;
        } else shown = now;
    }
    static const std::string skip_asked = os::env("PS2_PRESENT_SKIP");
    static const bool check_same = skip_asked == "check";  // PS2_PRESENT_SKIP=check: present every picture, but prove each "unchanged" call by reading the picture back
    static const bool skip_same = check_same || (skip_asked.empty() ? kSkipSamePictures : skip_asked != "0");
    static const bool show_again = skip_asked == "1" ? false : kPresentEveryRefresh;
    bool repeat = false;  // an unchanged picture shown again (show_again)
    if (skip_same && !g_live) {
        std::uint32_t key[29];
        picture_key(src, key);
        const std::uint64_t work = picture_work();
        const bool same = g_same.valid && g_same.work == work && g_same.skipped_in_row < kMaxSkipped && std::memcmp(key, g_same.key, sizeof key) == 0;
        if (check_same) {
            std::vector<std::uint32_t> pixels;
            std::uint32_t w = 0, h = 0;
            display(src, pixels, w, h);
            std::uint64_t hash = 1469598103934665603ull;
            for (const std::uint32_t px : pixels) hash = (hash ^ px) * 1099511628211ull;
            if (same) {
                ++g_same.checked;
                if (hash != g_same.hash) {
                    if (g_same.mismatched++ < 20) std::fprintf(stderr, "[present-check] picture %llu was called unchanged but its pixels differ\n", static_cast<unsigned long long>(g_same.looked));
                }
            }
            g_same.hash = hash;
            if (++g_same.looked % 600 == 0)
                std::fprintf(stderr, "[present-check] %llu pictures, %llu called unchanged, %llu of those differ\n", static_cast<unsigned long long>(g_same.looked), static_cast<unsigned long long>(g_same.checked), static_cast<unsigned long long>(g_same.mismatched));
        } else if (same) {
            ++g_same.skipped_in_row;
            ++g_same.skipped;
            if (!show_again || !g_have_previous) {
                log.skipped(true);
                return true;
            }
            repeat = true;
        }
        if (!repeat) {
            std::memcpy(g_same.key, key, sizeof key);
            g_same.work = work;
            g_same.valid = true;
            g_same.skipped_in_row = 0;
            ++g_same.shown;
        }
    }
    log.skipped(false);
    if (repeat) {
        // the last picture again, as present_again makes it (its fields are still in the scratch buffer), through the same hand-over
        const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
        const float aspect = picture_aspect(sw, sh);
        const float vw = std::min(sw, sh * aspect), vh = vw / aspect;
        std::uint32_t raw[8];
        std::memcpy(raw, g_last_raw, sizeof raw);
        raw[5] = static_cast<std::uint32_t>(vw);
        raw[6] = static_cast<std::uint32_t>(vh);
        raw[7] = ps2::video_options();
        post::drain();
        const bool ran = smaa::last_ran;  // this picture again: the other SMAA result is still the one before it
        const std::uint32_t blend_was = smaa::last_blend;
        smaa::last_ran = false;
        fill_blit(raw, post::g_blit);
        if (post::g_blit[15] && ran) post::g_blit[4] = blend_was, smaa::last_blend = blend_was;
        post::g_blit_pending = true;
    } else {
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    // the previous picture is there and the same size (blit.wgsl: bit 1 of `blend`, for the temporal anti-aliasing)
    const bool same_size = g_have_previous && g_last_width == src.width && g_last_height == src.height;
    const bool blend = src.halved && same_size && !weave_off;
    const std::uint32_t param = display_params(src, current);
    push_display(src, current, param);
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    const float aspect = picture_aspect(sw, sh);
    const float vw = std::min(sw, sh * aspect), vh = vw / aspect;
    const std::uint32_t blit[8] = {src.width * g_scale, src.height * g_scale, current, previous, (blend ? 1u : 0u) | (same_size ? 2u : 0u), static_cast<std::uint32_t>(vw), static_cast<std::uint32_t>(vh), ps2::video_options()};
    post::drain();  // the last picture is presented before this one's acquire
    fill_blit(blit, post::g_blit);  // written by the next submit (its job with the submit thread), before the frame's other writes
    post::g_blit_pending = true;
    ++g_field;
    g_have_previous = true;
    g_last_width = src.width;
    g_last_height = src.height;
    }
    if (log.on) log.lap(log.flush);
    static FakeStatus fake;
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("waiting for the next screen picture (wgpuSurfaceGetCurrentTexture)");
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<WGPUSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    ps2::hitch::enter_present_stage(nullptr);
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    if (log.on) log.lap(log.acquire);
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        submit();  // the chip still gets the work; only the screen misses this picture
        g_same.valid = false;  // the screen does not show this picture: the next one is presented even if it looks the same
        if (reconfigure) configure_surface();
        return true;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    const auto submit_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("submitting the picture (submit)");
    post::g_present_texture = st.texture;
    submit(target);
    post::g_present_texture = nullptr;
    present_shot();
    if (log.on) log.lap(log.submit);
    if (!post::g_presented_async) {  // else the submit thread presents it and releases the texture (post)
#ifndef __EMSCRIPTEN__
        ps2::hitch::enter_present_stage("presenting the picture (wgpuSurfacePresent)");
        {
            wt::Scope s(wt::kPresent);
            pace_present();
            surface_present();
        }
#endif
        ps2::hitch::enter_present_stage(nullptr);
        if (log.on) log.lap(log.present);
        if (const double ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - submit_from).count(); ms > kSlowMs) {
            static unsigned slow = 0;
            if (slow < 20 || slow % 100 == 0) std::fprintf(stderr, "[present] submitting and presenting a picture took %.0f ms (slow %u)\n", ms, slow + 1);
            ++slow;
        }
        wgpuTextureViewRelease(target);
        wgpuTextureRelease(st.texture);
    }
    ps2::hitch::enter_present_stage(nullptr);
    if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a picture whose hand-over took long, with the steps of it (docs/hitches.md)
        const double f = log.flush - flush0, a = log.acquire - acquire0, s = log.submit - submit0, p = log.present - present0;
        ps2::hitch::picture_times() = {f, a, s, p};
        if (f + a + s + p > ps2::hitch::threshold_ms())
            std::fprintf(stderr, "[hitch] hand-over of a picture took %.1f ms: flush %.1f, waiting for the next screen picture %.1f, submit %.1f, present %.1f\n", f + a + s + p, f, a, s, p);
        if (f + a + s + p > ps2::hitch::threshold_ms()) {
            const HitchWork *pictures[4] = {&g_hitch_now, &g_hitch_before[0], &g_hitch_before[1], &g_hitch_before[2]};
            for (int i = 0; i < 4; ++i) {
                const HitchWork &w = *pictures[i];
                std::fprintf(stderr, "[hitch]   given to the chip %d picture(s) ago: %u submits, %.2f MB of data;", i, w.submits, w.arena_bytes / 1048576.0);
                for (int k = 0; k < kPipelines; ++k)
                    if (w.commands[k]) std::fprintf(stderr, " %s %u cmds %llu groups;", kEntryPoints[k], w.commands[k], static_cast<unsigned long long>(w.groups[k]));
                std::fprintf(stderr, "\n");
            }
        }
        g_hitch_before[2] = g_hitch_before[1];
        g_hitch_before[1] = g_hitch_before[0];
        g_hitch_before[0] = g_hitch_now;
        g_hitch_now = HitchWork{};
    }
    log.picture();
    return true;
}

namespace {

// The overlay's shader: a triangle that covers the viewport (set to the panel's rectangle), each pixel read from the buffer.
constexpr const char *kOverlayShader = R"(
struct Rect { x: u32, y: u32, width: u32, height: u32 };
@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> rect: Rect;
@vertex
fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}
@fragment
fn fs(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    let x = min(u32(max(at.x - f32(rect.x), 0.0)), rect.width - 1u);
    let y = min(u32(max(at.y - f32(rect.y), 0.0)), rect.height - 1u);
    return unpack4x8unorm(pixels[y * rect.width + x]);
}
)";

bool make_overlay_pipeline() {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kOverlayShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    g_overlay.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_overlay.layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    color.blend = &blend;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_overlay.pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_overlay.rect = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    if (!g_overlay.pipeline) std::fprintf(stderr, "[gpu] cannot make the overlay's pipeline: the quick menu is not shown\n");
    return g_overlay.pipeline != nullptr;
}

}  // namespace

void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    post::drain();
    if (!rgba || !width || !height || !g_surface) {
        g_overlay.on = false;
        ++g_picture_epoch;
        return;
    }
    if (!g_overlay.pipeline && !make_overlay_pipeline()) return;
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    if (bytes > g_overlay.capacity) {
        if (g_overlay.group) wgpuBindGroupRelease(g_overlay.group);
        if (g_overlay.pixels) wgpuBufferRelease(g_overlay.pixels);
        g_overlay.capacity = std::max<std::uint64_t>(bytes, 1u << 20);
        g_overlay.pixels = make_buffer(g_overlay.capacity, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding = 0;
        be[0].buffer = g_overlay.pixels;
        be[0].size = WGPU_WHOLE_SIZE;
        be[1].binding = 1;
        be[1].buffer = g_overlay.rect;
        be[1].size = 16;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_overlay.layout;
        bd.entryCount = 2;
        bd.entries = be;
        g_overlay.group = wgpuDeviceCreateBindGroup(g_device, &bd);
    }
    ++g_picture_epoch;
    wgpuQueueWriteBuffer(g_queue, g_overlay.pixels, 0, rgba, bytes);
    const std::uint32_t rect[4] = {x, y, width, height};
    wgpuQueueWriteBuffer(g_queue, g_overlay.rect, 0, rect, sizeof rect);
    g_overlay.x = x;
    g_overlay.y = y;
    g_overlay.width = width;
    g_overlay.height = height;
    g_overlay.on = g_overlay.group != nullptr;
}

bool present_again() {
    if (!g_surface) return false;
    post::drain();
    apply_pending_scale();
    if (!g_have_previous) return false;
    // the same picture as the last present (its fields are still in the scratch buffer: the game draws nothing while it waits), with the
    // window's size and the picture look of now
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    const float aspect = picture_aspect(sw, sh);
    const float vw = std::min(sw, sh * aspect), vh = vw / aspect;
    std::uint32_t raw[8], words[16];
    std::memcpy(raw, g_last_raw, sizeof raw);
    raw[5] = static_cast<std::uint32_t>(vw);
    raw[6] = static_cast<std::uint32_t>(vh);
    raw[7] = ps2::video_options();
    const bool ran = smaa::last_ran;  // this picture again: the other result is still the one before it
    const std::uint32_t blend_was = smaa::last_blend;
    smaa::last_ran = false;
    fill_blit(raw, words);
    if (words[15] && ran) words[4] = blend_was, smaa::last_blend = blend_was;
    wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, words, 32);
    if (words[15]) wgpuQueueWriteBuffer(g_queue, g_smaa_params, 0, words + 8, 32);
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(g_surface, &st);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        if (st.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || st.status == WGPUSurfaceGetCurrentTextureStatus_Lost) configure_surface();
        return false;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    submit(target);
#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(g_surface);
#endif
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
    return true;
}

double busy_ms() {
    if (!g_measured) return 0.0;
    return static_cast<double>(g_busy_est_ns) / 1e6;
}

struct Copy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t size = 0, order = 0;
    std::uint32_t width = 0, height = 0;
    bool busy = false, ready = false;
};
Copy g_copies[3];
std::uint64_t g_copy_order = 0;

bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    post::drain();
    g_last_src = src;
    apply_pending_scale();
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
    Copy *newest = nullptr;
    for (Copy &c : g_copies)
        if (c.ready && (!newest || c.order > newest->order)) newest = &c;
    if (newest) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(newest->width) * newest->height * 4;
        const void *mapped = wgpuBufferGetConstMappedRange(newest->buffer, 0, bytes);
        if (mapped) {
            rgba.resize(static_cast<std::size_t>(newest->width) * newest->height);
            std::memcpy(rgba.data(), mapped, bytes);
            width = newest->width;
            height = newest->height;
        }
        for (Copy &c : g_copies)
            if (c.ready && c.order <= newest->order) {
                wgpuBufferUnmap(c.buffer);
                c.ready = c.busy = false;
            }
        if (!mapped) newest = nullptr;
    }
    Copy *slot = nullptr;
    for (Copy &c : g_copies)
        if (!c.busy) slot = &c;
    if (slot) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(src.width) * src.height * g_scale * g_scale * 4;
        if (slot->size < bytes) {
            if (slot->buffer) wgpuBufferRelease(slot->buffer);
            slot->size = bytes;
            slot->buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        flush_all();
        const std::uint32_t param = display_params(src, 0);
        push_display(src, 0, param);
        submit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, 0, slot->buffer, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        slot->busy = true;
        slot->order = ++g_copy_order;
        slot->width = src.width * g_scale;
        slot->height = src.height * g_scale;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *copy, void *) {
            Copy &c = *static_cast<Copy *>(copy);
            if (status == WGPUMapAsyncStatus_Success) c.ready = true;
            else c.busy = false;
        };
        cb.userdata1 = slot;
        wgpuBufferMapAsync(slot->buffer, WGPUMapMode_Read, 0, bytes, cb);
    }
    return newest != nullptr;
}

bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    g_last_src = src;
    apply_pending_scale();
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, 0, param);
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    read_back(g_scratch, rgba.size() * 4, rgba.data());
    return true;
}

}

namespace ps2::gs::gpu {
std::uint64_t present_gaps_seen() { return g_present_gaps_seen.load(std::memory_order_acquire); }
float present_gap(std::uint64_t i) { return g_present_gaps[i % 256]; }
void set_fast(bool on) { g_fast.store(on, std::memory_order_relaxed); }
void note_emulation_wait(double ms) {   // host window.cpp, at each vblank: how long the emulation thread waited for the drawing thread
    g_emu_vblanks.fetch_add(1, std::memory_order_relaxed);
    if (ms > 0.5) g_emu_waits.fetch_add(1, std::memory_order_relaxed);
}
void adapter_ids(std::uint32_t &vendor, std::uint32_t &device) { vendor = g_vendor_id, device = g_device_id; }
std::string adapter_name() { return g_adapter_name; }
void set_detail(bool on) { g_detail.store(on, std::memory_order_relaxed); }
}  // namespace ps2::gs::gpu
