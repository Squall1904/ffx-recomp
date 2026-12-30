#include "ps2/ee_live.hpp"

#ifdef __EMSCRIPTEN__

// The browser build has no compiler to call: code the build does not know still stops the game there.
namespace ps2::ee::live {
void start(const std::string &, const std::string &, const std::string &) {}
void start(std::span<const std::uint8_t>, const std::string &, const std::string &) {}
bool active() { return false; }
bool translate_missing(std::uint32_t) { return false; }
void frame_tick() {}
}  // namespace ps2::ee::live

#else

#include "live_build.hpp"

#include "eerecomp_gen.hpp"
#include "ps2/crash.hpp"
#include "ps2/ee_live_abi.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/disc.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The headers the generated code includes, embedded in the runner (cmake/embed.cmake) so the library is compiled against exactly the
// layouts this runner has, whatever sits next to it.
extern const char kLiveHdrCpu[], kLiveHdrFpu[], kLiveHdrVu[], kLiveHdrMemory[], kLiveHdrMmi[], kLiveHdrGenerated[], kLiveHdrEeLiveAbi[];

namespace lb = ::ps2::live;
namespace fs = std::filesystem;

namespace ps2 {
bool has_exact_code(std::uint32_t pc);  // dispatch.cpp: all checks of the module that serves pc hold
bool has_exact_code_all(const std::vector<std::uint32_t> &places);  // the same for every place of a list, in one look
// dispatch.cpp: a library of a loaded program that the game has partly taken for data, taken in again without that part
bool adopt_with_hole(std::uint32_t lo, std::uint32_t hi, std::uint32_t &hole_lo, std::uint32_t &hole_hi, std::uint32_t &module_lo, std::uint32_t &module_hi, std::string &name);
}

namespace ps2::ee::live {
void translate_program_calls(const std::vector<std::uint32_t> &calls_out);   // (below: pretranslate uses it)

namespace {

// Bump when recomp/codegen.cpp or recomp/analysis.cpp change what they write for the same code in a way the headers do not show: an
// old library would otherwise still be loaded (the cache also drops libraries of another runner version by the stamp).
constexpr const char *kGeneratorVersion = "ee-live 4";

using Clock = lb::Clock;

// A window translated in the background (frame_tick): made by the worker thread from a copy of the window, switched in by the emulation
// thread.
enum JobState { kQueued, kRunning, kBuilt, kFailed, kCancelled };

struct BgJob {
    std::uint32_t base = 0;
    std::string name;                     // window_name() of the image
    std::vector<std::uint8_t> image;      // the window as it was when its content settled
    std::uint64_t frame = 0;              // the frame it was queued in
    Clock::time_point queued = Clock::now();
    std::atomic<int> state{kQueued};
    std::atomic<bool> urgent{false};      // the game waits for it: the compilers go to normal priority
    std::atomic<bool> cancel{false};      // the window changed under it: end the build, nobody wants the result
    bool quick = false;                   // built with little optimisation (State::quick_flags): the game may be about to wait for it
    bool upgrade = false;                 // the window has a quick library already: this one is the same code with the normal flags
    bool sparse = false;                  // a loaded program (not a window): checked by the first words of its functions
    bool prefetch = false;                // code of a loaded program, translated as soon as it appeared (watch_flat), before the game runs it
    bool pre = false;                     // made by pretranslate: the candidates were collected already (memory moves on to the next program)
    std::uint32_t text_begin = 0, text_end = 0;   // a prefetch: where the code is (LiveRequest::text_begin/end)
    std::vector<std::uint32_t> candidates;   // pointers into the image that were found in memory when the quick library was made
    std::vector<std::uint32_t> entries;      // the entry points the quick library was made from (the worker adds the ones it found itself)
    std::set<std::uint32_t> accepted;        // the entries that turned out to be code (filled in by the worker)
    std::set<std::uint32_t> quick_accepted;  // an upgrade: what the quick library of this image serves, which this library must cover too
    // Filled in by the worker before the state turns kBuilt or kFailed.
    fs::path library;
    std::string error;
    bool no_code = false;                 // the window holds no code (data): nothing to translate, not a failure
    lb::Timing timing;
    double seconds = 0;                   // the worker's time on it
    std::size_t code = 0, files = 0, entry_points = 0, static_calls = 0, known_entries = 0;
    std::vector<std::uint32_t> calls_out;    // calls of the translated code out of the image (LiveResult::calls_out)
};

// What frame_tick knows of one code window.
struct Watch {
    std::uint64_t hash = 0;
    std::uint32_t extent = 0;
    int stable = 0;                       // how many checks in a row saw the same content
    bool handled = false;                 // this content was looked at already (a job was made, or none was needed)
    int jobs = 0;                         // background jobs made for this window so far
};

struct State {
    std::vector<std::uint8_t> program;  // ELF bytes, also available without an external boot file
    fs::path cache;         // ee-live: the libraries
    fs::path game_dir;      // the folder port.sh made, or empty (entries.txt, overlays\)
    fs::path compiler;
    std::vector<std::uint32_t> windows;   // bases of the code windows of the program
    std::vector<std::pair<std::uint32_t, std::uint32_t>> segments;   // the code the program itself has: {address, size}
    std::vector<std::pair<std::uint32_t, std::uint32_t>> file_segments;   // everything the executable's file fills, code or data: {address, size in memory}
    std::uint64_t stamp = 0;
    std::vector<std::string> flags;
    std::vector<std::string> pre_flags;   // for what is translated beforehand (pretranslate)
    std::vector<std::string> quick_flags; // for the first translation of a window, which the game waits for: fast to compile, slower code
    bool two_step = false;                // quick_flags differ from flags: such a library is followed by one made with flags, in the background
    std::set<std::string> fast;           // window images whose whole library is a quick one, still to be made again (marker files)
    std::atomic<int> priority_work{0};    // stops and background builds the game may wait for: the builds that only improve code hold back meanwhile
    std::size_t jobs = 4;                 // compiler processes at a time for a background build
    std::size_t jobs_now = 4;             // for a build the game waits for: every processor thread there is
    bool keep_work = false;
    // PS2_EE_LIVE_PRE_BG=1: this runner translates the programs of the disc beforehand (pretranslate) while the game itself runs in
    // another process on the same cache (the launcher's "Skip and play"): its builds are named apart, it leaves the game's work folders
    // alone, builds one program at a time below normal priority and writes how far it is to pre-progress.txt.
    bool pre_bg = false;
    // the library files loaded so far (their names): PS2_EE_LIVE_RESCAN=1 loads the ones another process adds to the cache meanwhile
    std::mutex loaded_mutex;
    std::set<std::string> loaded_files;
    bool ready = false;     // a compiler was found and the cache folder is usable: misses can be translated
    bool headers = false;   // under prep_mutex
    // The builds made beforehand (pretranslate) load one precompiled header (live_build.cpp, build_pch) instead of parsing the runtime's
    // headers in each of their 537 files: made once at the first such build, under prep_mutex; off when it could not be made, when a
    // build failed with it (that build is made again without it), or with PS2_LIVE_PCH=0.
    bool pch_tried = false;
    fs::path pch;
    int failures = 0;
    std::set<std::uint32_t> failed;       // addresses that were tried and did not work: not again
    std::map<std::string, std::string> overlay_kept;   // image name -> the image in overlays\ that stands for it (itself, or a near copy that was there before)
    bool overlay_limit_said = false;      // the log line about the overlay limits was written
    std::set<std::string> whole;          // window images that were translated as a whole (marker files in the cache): later misses translate only what they reach
    std::set<std::uint32_t> flat_started; // bases of loaded-code runs (memory the program never mentions) that were translated as a whole in this run
    // Where loaded programs keep their code (Final Fantasy X: 0x01B00000 up, a new one for each spell, skill and summon): learnt from the
    // stops in them and kept in flat-spans.txt in the cache folder. watch_flat looks at these few KiB every other frame and translates new
    // code in the background as soon as it has stopped changing, so that the game, which runs it a little later, does not wait.
    struct FlatSpan {
        std::uint32_t begin = 0, end = 0;
        std::uint64_t hash = 0;
        int stable = 0;
        bool handled = true;
        std::map<std::uint32_t, std::uint64_t> code_sig;   // the code of each stretch at the last look, by its first function (code_signature)
        // the last image of each stretch sent to be translated ahead, and how many times since it came back with only a few words changed
        struct Sent {
            std::vector<std::uint8_t> image;
            int churn = 0;
            bool told = false;
        };
        std::map<std::uint32_t, Sent> sent;
    };
    std::vector<FlatSpan> flat_spans;
    std::uint32_t flat_tick = 0;
    std::size_t prefetched = 0, prefetch_hits = 0;
    std::unique_ptr<recomp::StaticProgram> program_analysis;   // built at the first translation, for the calls into a window (under prep_mutex)
    std::vector<std::uint32_t> main_entries;
    bool analysed = false;
    std::size_t libraries = 0;            // loaded from the cache or made in this run
    Clock::time_point began = Clock::now();

    // Background translation of settled windows. Everything here but what is marked is used by the emulation thread only.
    bool background = true;               // PS2_EE_LIVE_BG=0 switches it off
    bool verbose = false;                 // PS2_EE_LIVE_VERBOSE=1: one line for every window that settles
    std::vector<Watch> watch;             // one per window
    std::uint32_t tick = 0;
    std::vector<std::shared_ptr<BgJob>> active;   // queued, running, or finished and not yet taken
    std::set<std::string> bg_seen;        // image names a job was made for (not again)
    struct Started {                      // a window a job was made for: its 16 KiB units, so that a window inside it is not translated again
        std::uint32_t base = 0, size = 0;
        std::vector<std::uint64_t> units;
    };
    std::vector<Started> started;
    int bg_failures = 0;
    std::uint64_t looks = 0, look_us = 0, look_max_us = 0;   // the cost of frame_tick's look at the windows
    std::mutex mutex;                     // guards queue, done, worker_started
    std::condition_variable wake;
    std::deque<std::shared_ptr<BgJob>> queue;
    std::vector<std::shared_ptr<BgJob>> done;
    std::atomic<std::size_t> done_count{0};
    bool worker_started = false;
    std::size_t workers = 0;              // worker threads started (under mutex)
    std::set<std::uint32_t> program_calls;  // pretranslate: what the translated programs call outside themselves
    bool calls_known = false;               // pretranslate: the cache already has the program calls translated (pretranslated3.mark)
    bool pretranslating = false;          // pretranslate() runs: many builds at a time, each with few compiler processes
    std::atomic<int> worker_busy{0};      // workers in the middle of a build
    std::atomic<bool> quitting{false};
    std::mutex prep_mutex;                // the headers in the cache and the program analysis: made once, by whoever needs them first
    std::mutex generate_mutex;            // the translator is used by one thread at a time
    std::thread prepare;                  // reads the program ahead of the first window translation (prepare_in_background)
    bool prepare_started = false;         // emulation thread only
};

State *g = nullptr;  // never freed: a compile may still be running while the process ends

// One write per line, so that lines of two threads do not mix.
void say(const char *format, auto... args) {
    char text[4096];
    const int n = std::snprintf(text, sizeof text, "[ee-live +%.1fs f%llu] ", lb::seconds_since(g->began), static_cast<unsigned long long>(ps2::frame_count()));
    if constexpr (sizeof...(args) == 0) std::snprintf(text + n, sizeof text - static_cast<std::size_t>(n), "%s", format);
    else std::snprintf(text + n, sizeof text - static_cast<std::size_t>(n), format, args...);
    std::string line = text;
    line += '\n';
    std::fputs(line.c_str(), stderr);
}

EeLiveHost &host() {
    static EeLiveHost h = [] {
        EeLiveHost x{};
        x.layout = static_cast<std::uint64_t>(sizeof(Cpu)) | (static_cast<std::uint64_t>(sizeof(EeLiveHost)) << 32);
        x.ram = g_ram;
        x.spr = g_spr;
        x.watch_on = g_watch_on;
        x.watch_base = g_watch_base;
        x.watch_end = g_watch_end;
        x.dispatch = &ps2::dispatch;
#define X(R, name, params, args) x.name = &ps2::name;
        PS2_EE_LIVE_FUNCTIONS(X)
#undef X
        return x;
    }();
    return h;
}

// Loads one library of the cache and adds its modules to the ones the game has. False when it is not usable.
bool load_library(const fs::path &path, std::size_t &modules, int rank) {
    void *library = lb::open_library(path);
    if (!library) return false;
    using StampFn = std::uint64_t (*)();
    using InitFn = const ModuleInfo *(*)(const EeLiveHost *, std::uint32_t *);
    const auto stamp = reinterpret_cast<StampFn>(lb::find_symbol(library, "ps2_ee_live_stamp"));
    const auto init = reinterpret_cast<InitFn>(lb::find_symbol(library, "ps2_ee_live_init"));
    if (!stamp || !init || stamp() != g->stamp) return false;  // stays loaded: it cannot be unloaded safely, and it is rare
    crash::note_live_library(crash::Thread::LiveEe, reinterpret_cast<const void *>(init));  // a crash in it is named as live game code
    std::uint32_t n = 0;
    const ModuleInfo *table = init(&host(), &n);
    if (!table || !n) return false;
    // Checks of the entries that only a guess found (recomp::HeadChecks): a library from before them has no such function.
    using SoftFn = const std::uint32_t *(*)(std::uint32_t, std::uint32_t *);
    const auto soft_of = reinterpret_cast<SoftFn>(lb::find_symbol(library, "ps2_ee_live_soft"));
    std::vector<ps2::SoftChecks> soft(n);
    if (soft_of)
        for (std::uint32_t k = 0; k < n; ++k) soft[k].words = soft_of(k, &soft[k].count);
    ps2::add_modules_ranked(table, n, rank, soft.data());
    modules += n;
    ++g->libraries;
    {
        std::lock_guard lock(g->loaded_mutex);
        g->loaded_files.insert(ps2::os::utf8(path.filename()));
    }
    return true;
}

bool is_cache_library(const fs::path &p, std::string &prefix);

// PS2_EE_LIVE_RESCAN=1 (the launcher's "Skip and play": the programs of the disc are translated beforehand by another process while the
// game runs): every few seconds the libraries that process added to the cache are loaded, so an effect it has made already needs no
// build when the game first shows it. A library appears whole (it is moved into the cache when it is done).
void rescan_main() {
    const std::string mine = lb::hex(g->stamp >> 32, 8);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        std::vector<fs::path> fresh;
        std::error_code error;
        for (fs::directory_iterator it(g->cache, error), end; !error && it != end; it.increment(error)) {
            std::string prefix;
            std::error_code kind;
            if (!it->is_regular_file(kind) || !is_cache_library(it->path(), prefix) || prefix != mine) continue;
            std::lock_guard lock(g->loaded_mutex);
            if (!g->loaded_files.count(ps2::os::utf8(it->path().filename()))) fresh.push_back(it->path());
        }
        std::sort(fresh.begin(), fresh.end());
        std::size_t modules = 0, files = 0;
        for (const fs::path &p : fresh) {
            const std::string name = ps2::os::utf8(p.filename());
            if (load_library(p, modules, name.find('q', 9) == std::string::npos ? 1 : 0)) ++files;
            else {
                std::lock_guard lock(g->loaded_mutex);
                g->loaded_files.insert(name);   // not usable: not tried again
            }
        }
        if (files) say("loaded %zu libraries (%zu code windows) made beside the game", files, modules);
    }
}

bool is_cache_library(const fs::path &p, std::string &prefix) {
    const std::string name = ps2::os::utf8(p.filename());
    const std::size_t dash = name.find('-');
    if (dash != 8 || !name.ends_with(lb::kLibraryExtension)) return false;
    for (std::size_t i = 0; i < 8; ++i)
        if (!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    prefix = name.substr(0, 8);
    return true;
}

std::vector<std::uint8_t> read_file(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The captured windows in overlays\ are bounded, because the next build of the game translates every one of them. A window whose
// code shares its memory with data that keeps changing (Tekken 5 at 0x00488000: the loaded game's own tables) gets a new name, the
// CRC-32 of its content, at nearly every miss, and 1400 images of 256 KiB (374 MB) were written in a few runs. The rules:
//  - an image that differs from one already there in at most 1/16 of its words is the same code with other data: that image stands
//    for it (and is marked as just used), nothing is written, and the entry points go under the name of the one that is kept;
//  - at most kOverlaysPerBase images per window address, kOverlaysTotal in all, kOverlayBytes together. Past a limit the images
//    used least recently (by the time of the file) go: the folder keeps what the latest plays needed.
// 8 per address is enough for a game that loads one image per area into the same window (Silent Hill 2: a handful of areas a
// session), 32 in all and 16 MiB hold several windows at 256 KiB each, and the build analyses every image once: 32 stay quick.
// scripts/windows.py (capture and trim) uses the same numbers and the same rule for a folder that is too full from before.
// PS2_EE_LIVE_OVERLAYS=<total> lowers the total (a test of the limit).
constexpr std::size_t kOverlaysPerBase = 8, kOverlaysTotal = 32;
constexpr std::uint64_t kOverlayBytes = 16u << 20;

struct SavedOverlay {
    fs::path file;
    std::string name;
    std::uint32_t base = 0;
    std::uint64_t size = 0;
    fs::file_time_type time;
};

// <8 hex digits>_<8 hex digits>.bin: the names the runner and windows.py make (eerecomp reads other names too; those are left alone).
bool overlay_file(const fs::path &p, std::string &name, std::uint32_t &base) {
    name = ps2::os::utf8(p.stem());
    if (p.extension() != ".bin" || name.size() != 17 || name[8] != '_') return false;
    for (std::size_t i = 0; i < 17; ++i)
        if (i != 8 && !std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    base = static_cast<std::uint32_t>(std::stoul(name.substr(0, 8), nullptr, 16));
    return true;
}

std::vector<SavedOverlay> list_overlays(const fs::path &dir) {
    std::vector<SavedOverlay> all;
    std::error_code error;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        SavedOverlay o;
        if (!it->is_regular_file(error) || !overlay_file(it->path(), o.name, o.base)) continue;
        o.file = it->path();
        o.size = it->file_size(error);
        o.time = it->last_write_time(error);
        all.push_back(std::move(o));
    }
    return all;
}

// The same code with other data: at most 1/16 of the words differ (a different length counts as different words).
bool near_duplicate(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
    const std::size_t common = std::min(a.size(), b.size()) / 4, longest = std::max(a.size(), b.size()) / 4;
    std::size_t different = longest - common;
    for (std::size_t i = 0; i < common && different * 16 <= longest; ++i)
        if (std::memcmp(a.data() + i * 4, b.data() + i * 4, 4) != 0) ++different;
    return different * 16 <= longest;
}

// Removes the images past the limits, least recently used first; `keep` is never removed.
void trim_overlays(std::vector<SavedOverlay> all, const std::string &keep) {
    static const std::size_t total_limit = [] {
        const std::string v = ps2::os::env("PS2_EE_LIVE_OVERLAYS");
        const long n = v.empty() ? 0 : std::strtol(v.c_str(), nullptr, 10);
        return n > 0 ? std::min<std::size_t>(static_cast<std::size_t>(n), kOverlaysTotal) : kOverlaysTotal;
    }();
    std::stable_sort(all.begin(), all.end(), [&](const SavedOverlay &a, const SavedOverlay &b) {
        if ((a.name == keep) != (b.name == keep)) return a.name == keep;
        return a.time > b.time;
    });
    std::map<std::uint32_t, std::size_t> per_base;
    std::size_t kept = 0, removed = 0;
    std::uint64_t bytes = 0;
    for (const SavedOverlay &o : all) {
        const bool fits = per_base[o.base] < std::min(kOverlaysPerBase, total_limit) && kept < total_limit && bytes + o.size <= kOverlayBytes;
        if (fits || o.name == keep) {
            ++per_base[o.base];
            ++kept;
            bytes += o.size;
            continue;
        }
        std::error_code error;
        if (fs::remove(o.file, error)) ++removed;
    }
    if (removed && !g->overlay_limit_said) {
        g->overlay_limit_said = true;
        say("the folder overlays\\ is at its limit (%zu images per window address, %zu in all, %u MiB): removed %zu of the images used least recently; this is said once", std::min(kOverlaysPerBase, total_limit), total_limit,
            static_cast<unsigned>(kOverlayBytes >> 20), removed);
    }
}

// Saves a captured window image, or finds the saved one that stands for it; returns the name it is saved under.
std::string save_overlay(const fs::path &dir, const std::string &name, std::uint32_t base, const std::vector<std::uint8_t> &image) {
    std::error_code error;
    const auto touch = [&](const fs::path &f) { fs::last_write_time(f, fs::file_time_type::clock::now(), error); };
    const fs::path file = dir / (name + ".bin");
    if (fs::exists(file, error)) {
        touch(file);
        return name;
    }
    std::vector<SavedOverlay> all = list_overlays(dir);
    std::vector<const SavedOverlay *> same_base;
    for (const SavedOverlay &o : all)
        if (o.base == base) same_base.push_back(&o);
    std::sort(same_base.begin(), same_base.end(), [](const SavedOverlay *a, const SavedOverlay *b) { return a->time > b->time; });
    for (const SavedOverlay *o : same_base)
        if (o->size >= image.size() / 2 && o->size <= image.size() * 2 && near_duplicate(read_file(o->file), image)) {
            touch(o->file);
            return o->name;
        }
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char *>(image.data()), static_cast<std::streamsize>(image.size()));
    }
    SavedOverlay added;
    added.file = file;
    added.name = name;
    added.base = base;
    added.size = image.size();
    added.time = fs::file_time_type::clock::now();
    all.push_back(std::move(added));
    trim_overlays(std::move(all), name);
    return name;
}

// Puts what was found where port.sh keeps it, when the game folder has them: the entry point in entries.txt and the captured window
// in overlays\, so that the next build of the game translates it ahead of time (scripts/windows.py capture does the same).
void remember(const std::string &name, std::uint32_t base, const std::vector<std::uint8_t> &image, const std::vector<std::uint32_t> &entries, bool program) {
    if (g->game_dir.empty()) return;
    std::error_code error;
    // The image that stands for this one in overlays\ (itself unless a near copy was saved before): entries go under its name.
    std::string kept = name;
    const fs::path overlays = g->game_dir / "overlays";
    if (!program && fs::is_directory(overlays, error)) {
        const auto it = g->overlay_kept.find(name);
        if (it != g->overlay_kept.end()) kept = it->second;
        else g->overlay_kept[name] = kept = save_overlay(overlays, name, base, image);
    }
    const fs::path entries_file = g->game_dir / "entries.txt";
    if (fs::is_regular_file(entries_file, error)) {
        std::set<std::uint32_t> known;
        const recomp::Entries have = recomp::read_entries(ps2::os::utf8(entries_file));
        if (program) known.insert(have.main.begin(), have.main.end());
        else if (const auto it = have.modules.find(kept); it != have.modules.end()) known.insert(it->second.begin(), it->second.end());
        std::string text;
        for (const std::uint32_t entry : entries) {
            if (!known.insert(program ? entry : entry - base).second) continue;
            char token[96];
            if (program) std::snprintf(token, sizeof token, "%x\n", entry);   // an entry point of the program itself
            else std::snprintf(token, sizeof token, "%s:%x\n", kept.c_str(), entry - base);
            text += token;
        }
        if (!text.empty()) {
            // The file ends with a newline in the way port.sh writes it; if some other tool left it without, start a new line.
            bool needs_newline = false;
            if (std::ifstream in(entries_file, std::ios::binary | std::ios::ate); in && in.tellg() > 0) {
                in.seekg(-1, std::ios::end);
                needs_newline = in.get() != '\n';
            }
            std::ofstream out(entries_file, std::ios::binary | std::ios::app);
            if (needs_newline) out << '\n';
            out << text;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------- building

// What building one library gave. `why` is empty when the reason was already said (the compiler's own messages).
struct Built {
    bool ok = false;
    fs::path library;
    fs::path work;
    lb::Timing timing;
    recomp::LiveResult generated;
    std::size_t files = 0;
    std::string why;
};

// The analysis of the program itself (about half a second for a big game), made once: by whoever needs it first, or ahead of time by
// the thread prepare_in_background() starts. Everything that needs it waits for the lock.
void ensure_analysis() {
    std::error_code error;
    std::lock_guard lock(g->prep_mutex);
    if (g->analysed) return;
    g->analysed = true;
    if (!g->game_dir.empty() && fs::is_regular_file(g->game_dir / "entries.txt", error))
        g->main_entries = recomp::read_entries(ps2::os::utf8(g->game_dir / "entries.txt")).main;
    try {
        g->program_analysis = std::make_unique<recomp::StaticProgram>(recomp::Image::load(g->program), g->main_entries);
    } catch (const std::exception &e) {
        say("cannot read the program for its calls into the window: %s", e.what());
    }
}

// The part of the work that needs the program analysis: the calls the program itself makes into the window and what entries.txt knows
// of this image from before, as entry points of the first translation of the window.
void add_window_entries(recomp::LiveRequest &request, std::size_t &static_calls, std::size_t &known_entries) {
    std::error_code error;
    ensure_analysis();
    if (g->program_analysis)
        for (const std::uint32_t t : g->program_analysis->calls_into(request.base, static_cast<std::uint32_t>(request.image.size()))) {
            request.entries.push_back(t);
            ++static_calls;
        }
    if (!g->game_dir.empty() && fs::is_regular_file(g->game_dir / "entries.txt", error)) {
        const recomp::Entries have = recomp::read_entries(ps2::os::utf8(g->game_dir / "entries.txt"));
        if (const auto it = have.modules.find(request.name); it != have.modules.end())
            for (const std::uint32_t off : it->second) {
                request.entries.push_back(request.base + off);
                ++known_entries;
            }
    }
    std::sort(request.entries.begin(), request.entries.end());
    request.entries.erase(std::unique(request.entries.begin(), request.entries.end()), request.entries.end());
}

// Translates, compiles and links one request into a library file of the cache (not loaded yet). `what` names it in messages. A
// background build compiles below normal priority, never starves into normal on its own, and goes to normal when `urgent` is set.
Built build_library(recomp::LiveRequest request, const std::string &what, bool background, const std::atomic<bool> *urgent, const std::atomic<bool> *cancel, bool quick = false, bool upgrade = false) {
    Built b;
    // (the time and a count: two workers, or a worker and a stop, can start a build in the same millisecond)
    static std::atomic<unsigned> builds{0};
    const std::string id = lb::hex(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()), 11) +
                           lb::hex(builds++ & 0xFFFu, 3) + (g->pre_bg ? "p" : "") + (background ? "b" : "") + (quick ? "q" : "");
    request.prefix = "m_" + request.name + "_" + id + "_";
    request.stamp = g->stamp;
    b.work = g->cache / ("work-" + id);
    const fs::path src = b.work / "src";
    std::error_code error;
    fs::create_directories(src, error);
    {
        std::lock_guard lock(g->prep_mutex);
        if (error || !(g->headers = g->headers || lb::write_headers(g->cache / "include", {{"cpu.hpp", kLiveHdrCpu}, {"fpu.hpp", kLiveHdrFpu}, {"vu.hpp", kLiveHdrVu}, {"memory.hpp", kLiveHdrMemory}, {"mmi.hpp", kLiveHdrMmi}, {"generated.hpp", kLiveHdrGenerated}, {"ee_live_abi.hpp", kLiveHdrEeLiveAbi}}))) {
            b.why = "cannot write into " + ps2::os::utf8(g->cache) + ": the game stops";
            return b;
        }
    }
    auto t = Clock::now();
    {
        std::lock_guard lock(g->generate_mutex);
        b.generated = recomp::generate_live(request, src);
    }
    b.timing.generate = lb::seconds_since(t);
    if (!b.generated.ok) {
        b.why = "the translator could not use " + what + ": " + b.generated.error;
        return b;
    }

    const bool pre = request.unit_bits != 0;   // translated beforehand (pretranslate): the whole program in one unit
    bool table_merged = false;                 // table.cpp is now at the end of the unit: never compile it on its own as well
    if (pre) {
        // The table (table.cpp: the library's list of units and the functions it exports) goes at the end of the one unit: one file to
        // compile instead of two, half the compiler starts (1074 files for Final Fantasy X's 563 programs, 537 now). The unit's code
        // comes first so that table.cpp's PS2_LIVE_EE_DEFINE (the forwarding functions, ee_live_abi.hpp) is seen after its declarations.
        std::vector<fs::path> units;
        for (const auto &e : fs::directory_iterator(src, error))
            if (e.path().extension() == ".cpp" && e.path().filename() != "table.cpp") units.push_back(e.path());
        const fs::path table = src / "table.cpp";
        if (units.size() == 1 && fs::exists(table, error)) {
            std::ifstream in(table, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();
            std::ofstream out(units.front(), std::ios::binary | std::ios::app);
            out << "\n// ---- table.cpp\n" << text;
            out.close();
            // Not compiled on its own any more, whether or not it can be removed: an antivirus that holds the new file (Windows, Wine)
            // made the removal fail now and then, and both files were compiled: "duplicate symbol: ps2::vcallms" at the link, the
            // program not translated ahead (1 of 563 on Windows, 3 on Linux).
            table_merged = static_cast<bool>(out);
            if (table_merged) fs::remove(table, error);
        }
        std::lock_guard lock(g->prep_mutex);
        if (!g->pch_tried) {
            g->pch_tried = true;
            if (ps2::os::env("PS2_LIVE_PCH") != "0") {
                const auto t0 = Clock::now();
                const fs::path pch = g->cache / "include" / ("live-" + lb::hex(g->stamp, 16) + ".pch");
                if (lb::build_pch(g->compiler, g->pre_flags, g->cache / "include", "#define PS2_LIVE_EE 1\n#include \"ps2/generated.hpp\"\n", pch, g->cache / "work-pch")) {
                    g->pch = pch;
                    say("the runtime's headers precompiled once for the builds made beforehand, in %.1f s", lb::seconds_since(t0));
                } else {
                    say("the runtime's headers could not be precompiled (%s): each file reads them", ps2::os::utf8(g->cache / "work-pch" / "log.txt").c_str());
                }
            }
        }
    }

    lb::Job job;
    for (const auto &e : fs::directory_iterator(src, error))
        if (e.path().extension() == ".cpp" && !(table_merged && e.path().filename() == "table.cpp")) job.sources.push_back(e.path());
    // The biggest first: the compile ends when the last file does, so the long ones should not start last.
    std::sort(job.sources.begin(), job.sources.end(), [&](const fs::path &a, const fs::path &b) {
        std::error_code e1, e2;
        const auto sa = fs::file_size(a, e1), sb = fs::file_size(b, e2);
        return sa != sb ? sa > sb : a < b;
    });
    job.include_dir = g->cache / "include";
    job.work = b.work;
    job.library = b.work / ("library" + std::string(lb::kLibraryExtension));
    job.compiler = g->compiler;
    job.flags = quick ? g->quick_flags : pre ? g->pre_flags : g->flags;
    job.jobs = std::min(background ? g->jobs : g->jobs_now, job.sources.size());
    job.jobs_urgent = std::min(g->jobs_now, job.sources.size());
    if (g->pretranslating) job.jobs = job.jobs_urgent = std::min<std::size_t>(job.sources.size(), 2);   // many builds run side by side
    job.below_normal = background;   // a waiting game needs this now; a background build leaves the game its processors
    job.starve = !background;
    job.urgent = urgent;
    job.cancel = cancel;
    job.hold = upgrade ? &g->priority_work : nullptr;   // a build that only improves code waits while a stop or a build the game may need is under way
    job.say = [](const std::string &text) { say("%s", text.c_str()); };
    if (pre && !quick) {
        std::lock_guard lock(g->prep_mutex);
        job.pch = g->pch;
    }
    b.files = job.sources.size();
    if (!lb::compile_and_link(job, b.timing)) {
        if (job.pch.empty() || (cancel && cancel->load())) return b;   // the compiler's messages were said
        // Plan B: the precompiled header is set aside for the rest of this run and the build is made again the way it always was.
        {
            std::lock_guard lock(g->prep_mutex);
            g->pch.clear();
        }
        say("a build with the precompiled header failed: building it again without it, and the rest without it too");
        job.pch.clear();
        if (!lb::compile_and_link(job, b.timing)) return b;
    }

    b.library = g->cache / (lb::hex(g->stamp >> 32, 8) + "-" + id + lb::kLibraryExtension);
    fs::rename(job.library, b.library, error);
    if (error) {
        b.why = "cannot move the library into " + ps2::os::utf8(g->cache) + ": " + error.message();
        return b;
    }
    if (!g->keep_work) fs::remove_all(b.work, error);
    b.ok = true;
    return b;
}

// ---------------------------------------------------------------------------------------------------------------- background

// The worker threads: one background build at a time each, in the order the windows settled. The first takes any build; the second only
// builds the game may wait for (the ones that are not upgrades, which the queue keeps in front). An upgrade holds back its compilers while
// such a build is under way (BuildJob::hold), so with one worker a code of a new effect translated ahead (watch_flat) waited behind it, and
// a held upgrade that had files left to compile waited for that very build: the effect was not ready when the game ran it.
void worker_main(bool any) {
    crash::enter_thread(crash::Thread::LiveEe);
    for (;;) {
        std::shared_ptr<BgJob> job;
        {
            std::unique_lock lock(g->mutex);
            g->wake.wait(lock, [any] { return g->quitting.load() || (!g->queue.empty() && (any || !g->queue.front()->upgrade)); });
            if (g->quitting.load()) return;
            crash::test_poll(crash::Thread::LiveEe);
            job = g->queue.front();
            g->queue.pop_front();
            job->state = kRunning;
            ++g->worker_busy;
        }
        const auto began = Clock::now();
        recomp::LiveRequest request;
        request.base = job->base;
        request.image = job->image;
        request.name = job->name;
        request.focused = false;   // a first translation: all of the window
        request.sparse_checks = job->sparse;
        request.candidates = job->candidates;
        request.entries = job->entries;
        request.text_begin = job->text_begin;
        request.text_end = job->text_end;
        if (job->pre) request.unit_bits = 20;   // translated beforehand: the whole program in one file (eerecomp_gen.cpp)
        if (!job->prefetch) add_window_entries(request, job->static_calls, job->known_entries);
        if (job->prefetch && !job->pre && job->text_end > job->text_begin) {
            // Every word of memory that points into the code is a place the game may run through a table or a callback it keeps
            // elsewhere (Final Fantasy X ran an effect's code at 0x01B01088, named only by such a pointer, and stopped for a second).
            // The stop does the same look (pointers_into); here it is a plain read of memory the game goes on writing, which can only
            // add or miss a candidate, and the translator checks each one.
            const std::uint32_t lo = job->text_begin, span = job->text_end - job->text_begin;
            for (std::uint32_t at = 0; at + 4 <= kRamSize; at += 4) {
                std::uint32_t word;
                std::memcpy(&word, g_ram + at, 4);
                if (word - lo < span && !(word & 3u)) request.candidates.push_back(word);
            }
            std::sort(request.candidates.begin(), request.candidates.end());
            request.candidates.erase(std::unique(request.candidates.begin(), request.candidates.end()), request.candidates.end());
        }
        const Built built = g->quitting.load() || job->cancel.load() ? Built{} : build_library(request, "the window " + job->name, true, &job->urgent, &job->cancel, job->quick, job->upgrade);
        job->timing = built.timing;
        job->files = built.files;
        job->code = built.generated.code;
        job->calls_out = built.generated.calls_out;
        job->entry_points = built.generated.accepted.size();
        job->accepted = built.generated.accepted;
        // What this build was made from, whole: the upgrade of a quick library is made from the same entries and pointers
        job->entries = request.entries;
        job->candidates = request.candidates;
        job->library = built.library;
        job->error = built.why;
        job->no_code = !built.ok && built.generated.error.rfind("none of the entry points is code", 0) == 0;
        job->seconds = lb::seconds_since(began);
        // The library is opened here: the first opening of a new file (Windows' virus scanner looks through it) took tens of milliseconds
        // of the emulation thread, in the middle of a scene (Final Fantasy X, frame 65139 of 23/12); load_library finds it open already. Only
        // for code translated ahead, whose library is always taken in (finish_background): one that is dropped must stay removable.
        if (built.ok && job->prefetch && !job->pre) lb::open_library(built.library);
        if (!job->upgrade) --g->priority_work;
        {
            std::lock_guard lock(g->mutex);
            job->state = built.ok ? kBuilt : kFailed;
            g->done.push_back(job);
            g->done_count = g->done.size();
            --g->worker_busy;
        }
    }
}

void quit_worker() {
    if (!g->flat_spans.empty()) std::fprintf(stderr, "[ee-live] loaded programs: %zu translated ahead in the background, %zu of them caught the game waiting for the rest\n", g->prefetched, g->prefetch_hits);
    if (g->looks) std::fprintf(stderr, "[ee-live] background watch: %llu looks at %zu windows, %.0f us each on average, %.0f us at most; %zu windows translated in the background\n", static_cast<unsigned long long>(g->looks), g->windows.size(),
                               static_cast<double>(g->look_us) / static_cast<double>(g->looks), static_cast<double>(g->look_max_us), g->started.size());
    if (g->prepare.joinable()) g->prepare.join();
    if (!g->worker_started) return;
    g->quitting = true;
    g->wake.notify_all();
    lb::stop_all();   // a compile in progress ends, so that the worker does too
    for (int i = 0; i < 300 && g->worker_busy.load() > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

// The text of a marker file in the cache: which windows were translated as a whole, and whether by a quick build that is still to be
// followed by one with the normal flags.
void write_marker(const std::string &name, bool fast) {
    std::ofstream(g->cache / (lb::hex(g->stamp >> 32, 8) + "-whole-" + name + ".mark")) << (fast ? "fast\n" : "whole image translated\n");
}

void enqueue(const std::shared_ptr<BgJob> &job) {
    {
        std::lock_guard lock(g->mutex);
        // A build the game may wait for goes in front of the ones that only improve code.
        if (job->upgrade) g->queue.push_back(job);
        else {
            auto at = g->queue.begin();
            while (at != g->queue.end() && !(*at)->upgrade) ++at;
            g->queue.insert(at, job);
        }
        if (!g->worker_started) {
            g->worker_started = true;
            g->workers = 2;
            std::thread(worker_main, true).detach();
            std::thread(worker_main, false).detach();
        }
    }
    if (!job->upgrade) ++g->priority_work;
    g->active.push_back(job);
    g->wake.notify_all();   // (the worker for builds the game may wait for does not take an upgrade)
}

// A window with a quick library: the same code again with the normal flags, in the background. The game goes on meanwhile; at a frame
// boundary the better library is switched in, and it runs from then on (dispatch.cpp, ranks).
//
// `candidates` and `entries` are what the quick library was made from, and `quick_accepted` the entries it serves: the better library is
// made from the same, and it only replaces the quick one (the marker is cleared) when it serves all of them (finish_background).
void queue_upgrade(std::uint32_t base, const std::string &name, std::vector<std::uint8_t> image, bool sparse = false, std::vector<std::uint32_t> candidates = {}, std::vector<std::uint32_t> entries = {},
                   std::set<std::uint32_t> quick_accepted = {}) {
    if (!g->two_step || !g->background || !g->fast.count(name) || g->bg_failures >= 2) return;
    for (const std::shared_ptr<BgJob> &j : g->active)
        if (j->upgrade && j->name == name) return;
    auto job = std::make_shared<BgJob>();
    job->base = base;
    job->image = std::move(image);
    job->name = name;
    job->frame = ps2::frame_count();
    job->upgrade = true;
    job->sparse = sparse;
    job->candidates = std::move(candidates);
    job->entries = std::move(entries);
    job->quick_accepted = std::move(quick_accepted);
    if (g->verbose) say("window 0x%08X (image %s): the quick library is in use, making it again with the normal flags in the background", base, name.c_str());
    enqueue(job);
}

// Where the time of the translation beforehand goes (pretranslate prints it at the end): the parts of the builds summed over all of them,
// loading the libraries, the waits for free builds and the translations of programs served already. To see whether starting the compiler
// or the work itself costs the time (Linux through Wine took 605 s for what Windows does in ~130 s).
struct PreStats {
    double generate = 0, compile = 0, link = 0, build = 0, load = 0, wait = 0, calls = 0, cpu = 0;
    std::size_t builds = 0, files = 0;
};
PreStats g_pre_stats;

// The emulation thread: takes one finished build into use, if the window still holds what it was made from.
void finish_background(const std::shared_ptr<BgJob> &job) {
    std::error_code error;
    const std::uint32_t size = static_cast<std::uint32_t>(job->image.size());
    if (job->cancel.load()) {
        if (g->verbose) say("the background translation of window 0x%08X (image %s) was ended: the window changed", job->base, job->name.c_str());
        return;
    }
    if (job->no_code) {
        if (g->verbose) say("window 0x%08X (image %s) holds no code: nothing to translate", job->base, job->name.c_str());
        return;
    }
    if (job->prefetch && job->state != kBuilt) {   // a guess at new code that did not work: the game translates it when it runs it, as before
        say("the code at 0x%08X-0x%08X (image %s) was not translated ahead%s%s", job->text_begin, job->text_end, job->name.c_str(), job->error.empty() ? "" : ": ", job->error.c_str());
        return;
    }
    if (job->state != kBuilt) {
        say("the background translation of window 0x%08X (image %s) did not work%s%s", job->base, job->name.c_str(), job->error.empty() ? "" : ": ", job->error.c_str());
        if (++g->bg_failures >= 2) {
            g->background = false;
            say("no more windows are translated in the background (the game still translates what it needs when it needs it)");
        }
        return;
    }
    if (job->upgrade && job->prefetch) {
        // The code of a new effect again with the normal flags: it runs instead of the quick one wherever its checks pass.
        std::size_t modules = 0;
        if (!load_library(job->library, modules, 1)) return;
        g->fast.erase(job->name);
        write_marker(job->name, false);   // (see watch_flat: the next run takes this code from the cache)
        if (g->verbose)
            say("switched in the code of a loaded program at 0x%08X-0x%08X made with the normal flags, %.1f s after the quick one", job->text_begin, job->text_end, lb::seconds_since(job->queued));
        return;
    }
    if (job->upgrade) {
        // The window need not be the same any more: the library is of this content, serves it whenever it is in place (the check words say)
        // and is taken in like the others. It runs instead of the quick one from now on.
        std::size_t modules = 0;
        if (!load_library(job->library, modules, 1)) {
            say("the library made in the background does not load (%s)", ps2::os::utf8(job->library.filename()).c_str());
            if (++g->bg_failures >= 2) g->background = false;
            return;
        }
        // The quick library stays in use for what this one does not serve, so the image counts as upgraded only when this one serves every
        // entry the quick one did; otherwise the marker stays and a later look at the window makes it again.
        std::size_t missing = 0;
        for (const std::uint32_t entry : job->quick_accepted) missing += job->accepted.count(entry) == 0;
        if (missing) {
            say("the library of window 0x%08X (image %s) made with the normal flags lacks %zu of the %zu entries of the quick one: the quick library stays in use for them and the image still counts as quick", job->base, job->name.c_str(), missing, job->quick_accepted.size());
            return;
        }
        g->fast.erase(job->name);
        write_marker(job->name, false);
        say("switched in the library of window 0x%08X (image %s, %u KiB) made with the normal flags: %.1f s after the quick one (translate %.1f, compile %.1f, link %.1f), %zu instructions, %zu files", job->base, job->name.c_str(), size / 1024,
            lb::seconds_since(job->queued), job->timing.generate, job->timing.compile, job->timing.link, job->code, job->files);
        return;
    }
    // A result of a guess that went stale is dropped, never used: the window has to hold exactly the image that was translated, in size
    // and in every byte. (A library also checks every translated word of the code against the window each time it is entered, so a
    // wrong one could not run anyway; this keeps it from being loaded at all.)
    // (Code translated ahead is loaded even when data in its stretch changed meanwhile: its library checks the first words of each of its
    // functions whenever the game enters one, and Final Fantasy X keeps an effect's state among its code.)
    const bool same = job->prefetch || (recomp::window_extent(g_ram, kRamSize, job->base) == size && std::memcmp(g_ram + job->base, job->image.data(), size) == 0);
    if (!same) {
        say("dropped the background translation of window 0x%08X (image %s): the window changed while it was built", job->base, job->name.c_str());
        fs::remove(job->library, error);
        return;
    }
    // (a prefetch was made because some function of this code had no library that serves it: watch_flat looked)
    if (!job->prefetch && ps2::window_covered(job->base, size)) {
        say("the background translation of window 0x%08X (image %s) is not needed any more: another library serves it", job->base, job->name.c_str());
        return;
    }
    std::size_t modules = 0;
    const auto load_began = Clock::now();
    const bool loaded = load_library(job->library, modules, job->quick ? 0 : 1);
    if (job->pre) {
        g_pre_stats.load += lb::seconds_since(load_began);
        g_pre_stats.generate += job->timing.generate;
        g_pre_stats.compile += job->timing.compile;
        g_pre_stats.link += job->timing.link;
        g_pre_stats.cpu += job->timing.cpu;
        g_pre_stats.build += job->seconds;
        g_pre_stats.files += job->files;
        ++g_pre_stats.builds;
    }
    if (!loaded) {
        say("the library made in the background does not load (%s)", ps2::os::utf8(job->library.filename()).c_str());
        if (++g->bg_failures >= 2) g->background = false;
        return;
    }
    if (job->prefetch) {
        ++g->prefetched;
        if (job->pre) g->program_calls.insert(job->calls_out.begin(), job->calls_out.end());
        if (!job->pre) {   // (see watch_flat) this image is in the cache from now on, quick or with the normal flags
            g->whole.insert(job->name);
            if (job->quick) g->fast.insert(job->name);
            write_marker(job->name, job->quick);
        }
        if (!job->pre)
        say("switched in the code of a loaded program at 0x%08X-0x%08X (image %s), translated %.1f s after it appeared, before the game ran it (translate %.1f, compile %.1f, link %.1f): %zu entry points, %zu instructions",
            job->text_begin, job->text_end, job->name.c_str(), lb::seconds_since(job->queued), job->timing.generate, job->timing.compile, job->timing.link, job->entry_points, job->code);
        if (job->quick) {   // made quickly so that it is ready before the game runs it: now the same code with the normal flags, when the processors are free
            auto better = std::make_shared<BgJob>();
            better->base = job->base;
            better->name = job->name;
            better->image = job->image;
            better->frame = ps2::frame_count();
            better->upgrade = true;
            better->prefetch = true;
            better->sparse = true;
            better->text_begin = job->text_begin;
            better->text_end = job->text_end;
            better->candidates = job->candidates;
            enqueue(better);
        }
        return;
    }
    g->whole.insert(job->name);
    if (job->quick) g->fast.insert(job->name);
    write_marker(job->name, job->quick);
    remember(job->name, job->base, job->image, {}, false);
    say("switched in the background translation of window 0x%08X (image %s, %u KiB%s): settled at frame %llu, ready %.1f s later (translate %.1f, compile %.1f, link %.1f), %zu entry points%s%s, %zu instructions, %zu files",
        job->base, job->name.c_str(), size / 1024, job->quick ? ", quick" : "", static_cast<unsigned long long>(job->frame), lb::seconds_since(job->queued), job->timing.generate, job->timing.compile, job->timing.link, job->entry_points,
        job->static_calls ? " (calls of the program included)" : "", job->known_entries ? " (entries.txt included)" : "", job->code, job->files);
    if (job->quick) queue_upgrade(job->base, job->name, job->image, false, job->candidates, job->entries, job->accepted);
}

// The emulation thread: every finished background build, in the order they finished.
void take_finished() {
    std::vector<std::shared_ptr<BgJob>> finished;
    {
        std::lock_guard lock(g->mutex);
        finished.swap(g->done);
        g->done_count = 0;
    }
    for (const std::shared_ptr<BgJob> &job : finished) {
        g->active.erase(std::remove(g->active.begin(), g->active.end(), job), g->active.end());
        finish_background(job);
    }
}

// The emulation thread: the game needs code at pc, in the window at `base` that holds the image `name`. When a background build of
// exactly this image is under way the game waits for it (it goes to normal priority meanwhile); one that has not started is not worth
// waiting for. True when code for pc is there afterwards.
// A window run with the game on the window thread (ps2::g_options.keep_alive is set) must go on taking window messages while the game waits
// for a build of 15 to 35 s: otherwise Windows shows "not responding" after 5 s and ends the program when the player clicks the window
// (the end of a Metal Gear Solid 3 run with --frames-dir at the stage change: no crash line, exit code 127 in Git Bash; nothing crashed).
// The build then runs on a helper thread and this thread calls keep_alive about every 20 ms. Without keep_alive (the window has a thread of
// its own, headless runs) the work simply runs here.
template <class Work>
auto while_pumping(Work &&work) -> decltype(work()) {
    if (!ps2::g_options.keep_alive) return work();
    using Result = decltype(work());
    std::optional<Result> result;
    std::atomic<bool> finished{false};
    std::thread helper([&] {
        result.emplace(work());
        finished.store(true);
    });
    while (!finished.load()) {
        ps2::g_options.keep_alive();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    helper.join();
    return std::move(*result);
}

bool use_background(std::uint32_t pc, std::uint32_t base, const std::string &name) {
    std::shared_ptr<BgJob> job;
    for (const std::shared_ptr<BgJob> &candidate : g->active)
        if (candidate->base == base && candidate->name == name && !candidate->upgrade) job = candidate;   // an upgrade is not waited for: the window has a library
    if (!job) return false;
    if (job->state == kQueued) {
        std::lock_guard lock(g->mutex);
        const auto at = std::find(g->queue.begin(), g->queue.end(), job);
        if (at != g->queue.end()) {   // not started: the translation the game would wait for is the one it can start itself
            g->queue.erase(at);
            job->state = kCancelled;
            --g->priority_work;
            g->active.erase(std::remove(g->active.begin(), g->active.end(), job), g->active.end());
            return false;
        }
    }
    if (job->state == kRunning) {
        job->urgent = true;
        say("no translated code at 0x%08X: the background translation of window 0x%08X (image %s) is under way for %.1f s, the game waits for it", pc, base, name.c_str(), lb::seconds_since(job->queued));
        while (job->state.load() == kRunning) {
            if (ps2::g_options.keep_alive) ps2::g_options.keep_alive();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    take_finished();
    return ps2::has_code(pc);
}

std::uint64_t hash_words(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::size_t i = 0; i + 8 <= n; i += 8) {
        std::uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    return h;
}

// Code has "jr ra" in it every few hundred words; a window of data (tables, pictures, sound) hardly ever holds that word.
bool has_return(const std::uint8_t *p, std::size_t n) {
    for (std::size_t i = 0; i + 4 <= n; i += 4) {
        std::uint32_t w;
        std::memcpy(&w, p + i, 4);
        if (w == 0x03E00008u) return true;
    }
    return false;
}

bool all_zero(const std::uint8_t *p, std::size_t n) {
    for (std::size_t i = 0; i + 8 <= n; i += 8) {
        std::uint64_t w;
        std::memcpy(&w, p + i, 8);
        if (w) return false;
    }
    return true;
}

constexpr std::uint32_t kWatchEvery = 8;      // frames between two looks at the windows (about 0.13 s)
constexpr int kSettledChecks = 3;             // looks in a row that saw the same content: about 0.4 s of no change
constexpr int kJobsPerWindow = 4;             // background builds for one window in a run (a window that keeps changing is not chased)
constexpr std::size_t kMaxActive = 4;         // builds waiting for the worker

std::vector<std::uint64_t> unit_hashes(const std::uint8_t *p, std::uint32_t size) {
    std::vector<std::uint64_t> out;
    for (std::uint32_t at = 0; at + recomp::kWindowUnit <= size; at += recomp::kWindowUnit) out.push_back(hash_words(p + at, recomp::kWindowUnit));
    return out;
}

// Windows are 16 KiB steps in one area of memory, each reaching to the end of what the game wrote: a window sits inside another one that
// holds the same bytes. The translation of the bigger one has the code of the smaller one.
bool inside_started(std::uint32_t base, std::uint32_t extent, const std::vector<std::uint64_t> &units) {
    for (const State::Started &s : g->started) {
        if (base < s.base || base + extent > s.base + s.size || (base - s.base) % recomp::kWindowUnit) continue;
        const std::size_t first = (base - s.base) / recomp::kWindowUnit;
        if (std::equal(units.begin(), units.end(), s.units.begin() + static_cast<std::ptrdiff_t>(first))) return true;
    }
    return false;
}

// The content of window `base` (extent bytes) has stopped changing. Starts translating it in the background unless something serves it.
// False when it has to wait for the worker (the window is looked at again at the next look).
bool start_background(Watch &w, std::uint32_t base, std::uint32_t extent) {
    if (all_zero(g_ram + base, extent) || !has_return(g_ram + base, extent)) return true;   // empty, or data
    if (ps2::window_covered(base, extent)) {   // the build or an earlier library has this code
        // A quick library from an earlier run, or one made while the window was loading: the better one is made now that it is back.
        if (g->fast.empty() || w.jobs >= kJobsPerWindow) return true;
        const std::string name = recomp::window_name(base, g_ram + base, extent);
        if (!g->fast.count(name)) return true;
        if (g->active.size() >= kMaxActive) return false;
        ++w.jobs;
        queue_upgrade(base, name, std::vector<std::uint8_t>(g_ram + base, g_ram + base + extent));
        return true;
    }
    if (w.jobs >= kJobsPerWindow) return true;
    const std::vector<std::uint64_t> units = unit_hashes(g_ram + base, extent);
    if (inside_started(base, extent, units)) return true;
    if (g->active.size() >= kMaxActive) return false;
    auto job = std::make_shared<BgJob>();
    job->base = base;
    job->image.assign(g_ram + base, g_ram + base + extent);
    job->name = recomp::window_name(base, job->image.data(), job->image.size());
    if (g->whole.count(job->name) || !g->bg_seen.insert(job->name).second) return true;   // done before (a library of the cache, or an earlier job)
    job->frame = ps2::frame_count();
    job->quick = g->two_step;
    ++w.jobs;
    g->started.push_back({base, extent, units});
    if (g->verbose) say("window 0x%08X settled (%u KiB, image %s): translating it in the background while the game goes on", base, extent / 1024, job->name.c_str());
    enqueue(job);
    return true;
}

// A build whose window has changed (it is still being loaded, or the game put other code there) is of no use: end it, so that the
// build of what the window holds now does not wait behind it.
void drop_stale_jobs() {
    for (std::size_t i = 0; i < g->active.size();) {
        const std::shared_ptr<BgJob> job = g->active[i];
        const std::uint32_t size = static_cast<std::uint32_t>(job->image.size());
        // An upgrade (the quick library's code again with the normal flags) is never stale: it is made from its own copy of the image, its
        // result is checked word by word against the window whenever it is entered, and it only replaces a library that already serves
        // this code. A game that keeps data inside the code's 16 KiB units (Metal Gear Solid 3's stage images) changes the window all the time,
        // and before this the build of 60 to 90 s was ended every time, so that code stayed on the slower -O0 build for good.
        const bool state_ok = (job->state == kQueued || job->state == kRunning) && !job->upgrade && !job->prefetch;   // (a prefetch: see finish_background)
        const bool moved = !job->prefetch && recomp::window_extent(g_ram, kRamSize, job->base) != size;
        if (state_ok && !job->cancel.load() && (moved || std::memcmp(g_ram + job->base, job->image.data(), size) != 0)) {
            job->cancel = true;
            if (job->state == kQueued) {
                std::lock_guard lock(g->mutex);
                const auto at = std::find(g->queue.begin(), g->queue.end(), job);
                if (at != g->queue.end()) {
                    g->queue.erase(at);
                    job->state = kCancelled;
                    if (!job->upgrade) --g->priority_work;
                    g->active.erase(g->active.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
            }
        }
        ++i;
    }
}

// A window with code nobody serves has appeared: the stop that may follow it needs the analysis of the program, so it is made now, on a
// thread of its own, while the game still streams the window in or plays on.
void prepare_in_background() {
    if (g->prepare_started) return;
    g->prepare_started = true;
    g->prepare = std::thread([] {
        crash::enter_thread(crash::Thread::LiveEe);
        crash::test_poll(crash::Thread::LiveEe);
        ensure_analysis();
    });
}

void watch_windows() {
    const auto began = Clock::now();
    drop_stale_jobs();
    std::vector<std::pair<std::uint32_t, std::size_t>> settled;   // {base, window}
    for (std::size_t i = 0; i < g->windows.size(); ++i) {
        const std::uint32_t base = g->windows[i];
        if (base >= kRamSize || kRamSize - base < recomp::kWindowUnit) continue;
        Watch &w = g->watch[i];
        const std::uint32_t extent = recomp::window_extent(g_ram, kRamSize, base);
        const std::uint64_t hash = hash_words(g_ram + base, extent);
        if (hash != w.hash || extent != w.extent) {
            static const std::string trace = ps2::os::env("PS2_EE_LIVE_WATCH");   // debugging: hex bases of windows whose changes are said
            if (!trace.empty() && trace.find(lb::hex(base, 8)) != std::string::npos) say("window 0x%08X changed: %u KiB, hash %016llx", base, extent / 1024, static_cast<unsigned long long>(hash));
            w.hash = hash;
            w.extent = extent;
            w.stable = 0;
            w.handled = false;
            if (!g->prepare_started && !all_zero(g_ram + base, extent) && has_return(g_ram + base, extent) && !ps2::window_covered(base, extent)) prepare_in_background();
            continue;
        }
        if (w.handled || ++w.stable < kSettledChecks) continue;
        w.handled = true;
        settled.emplace_back(base, i);
    }
    // The lowest and the biggest first, so that a window inside another one finds the other one started.
    std::sort(settled.begin(), settled.end(), [](const auto &a, const auto &b) { return a.first != b.first ? a.first < b.first : g->watch[a.second].extent > g->watch[b.second].extent; });
    for (const auto &[base, i] : settled)
        if (!start_background(g->watch[i], base, g->watch[i].extent)) g->watch[i].handled = false;
    const std::uint64_t us = static_cast<std::uint64_t>(lb::seconds_since(began) * 1e6);
    ++g->looks;
    g->look_us += us;
    g->look_max_us = std::max(g->look_max_us, us);
    if (g->verbose && g->looks % 100 == 0)
        say("background watch: %llu looks at %zu windows, %.0f us each on average, %.0f us at most", static_cast<unsigned long long>(g->looks), g->windows.size(), static_cast<double>(g->look_us) / static_cast<double>(g->looks), static_cast<double>(g->look_max_us));
}

// ---------------------------------------------------------------------------------------------------------------- loaded programs

fs::path flat_file() { return g->cache / "flat-spans.txt"; }

void save_flat_spans() {
    std::ofstream out(flat_file(), std::ios::binary);
    for (const State::FlatSpan &f : g->flat_spans) out << lb::hex(f.begin, 8) << ' ' << lb::hex(f.end, 8) << '\n';
}

void load_flat_spans() {
    std::ifstream in(flat_file(), std::ios::binary);
    std::string a, b;
    while (in >> a >> b) {
        State::FlatSpan f;
        f.begin = static_cast<std::uint32_t>(std::strtoul(a.c_str(), nullptr, 16));
        f.end = static_cast<std::uint32_t>(std::strtoul(b.c_str(), nullptr, 16));
        if (f.end > f.begin && f.end <= kRamSize && f.end - f.begin <= 0x80000u) g->flat_spans.push_back(f);
    }
    // spans that overlap or touch are one (the file could hold 01AFC000-01B1C000 and 01B14000-01B20000: two looks at the same memory)
    std::sort(g->flat_spans.begin(), g->flat_spans.end(), [](const State::FlatSpan &x, const State::FlatSpan &y) { return x.begin < y.begin; });
    std::vector<State::FlatSpan> merged;
    for (const State::FlatSpan &f : g->flat_spans)
        if (!merged.empty() && f.begin <= merged.back().end && std::max(f.end, merged.back().end) - merged.back().begin <= 0x80000u)
            merged.back().end = std::max(merged.back().end, f.end);
        else
            merged.push_back(f);
    if (merged.size() != g->flat_spans.size()) {
        g->flat_spans = std::move(merged);
        save_flat_spans();
    }
}

// A stop in a loaded program found its code in [lo, hi): that memory (in steps of 16 KiB, and 16 KiB more on each side for a bigger
// program next time) is watched from now on.
void learn_flat_span(std::uint32_t lo, std::uint32_t hi) {
    constexpr std::uint32_t kUnit = recomp::kWindowUnit, kMaxSpan = 0x40000u;
    if (hi <= lo || hi - lo > kMaxSpan) return;
    std::uint32_t b = (lo & ~(kUnit - 1)) > kUnit ? (lo & ~(kUnit - 1)) - kUnit : 0, e = std::min<std::uint32_t>(((hi + kUnit - 1) & ~(kUnit - 1)) + kUnit, kRamSize);
    for (State::FlatSpan &f : g->flat_spans)
        if (b <= f.end && f.begin <= e) {   // overlaps or touches one that is known: one span
            if (b >= f.begin && e <= f.end) return;
            const std::uint32_t nb = std::min(b, f.begin), ne = std::max(e, f.end);
            if (ne - nb > kMaxSpan) return;
            f.begin = nb;
            f.end = ne;
            f.handled = true;
            save_flat_spans();
            say("loaded programs keep their code at 0x%08X-0x%08X: watched from now on, new code there is translated before the game runs it", nb, ne);
            return;
        }
    if (g->flat_spans.size() >= 8) return;
    State::FlatSpan f;
    f.begin = b;
    f.end = e;
    f.hash = hash_words(g_ram + b, e - b);
    g->flat_spans.push_back(f);
    save_flat_spans();
    say("loaded programs keep their code at 0x%08X-0x%08X: watched from now on, new code there is translated before the game runs it", b, e);
}

// The stretches of [begin, end) between runs of at least 16 zero words that hold a "jr ra": the code of a loaded program (its tables
// of pointers and its data have no return in them).
// A stretch still open at `end` is followed up to `limit`: a program that starts in the span may be longer than the span (Final Fantasy X:
// Valefor's first summon ran 0x01B04890-0x01B17B88 while the span stopped at 0x01B0C000, and the game waited 0.9 s for its tail).
std::vector<std::pair<std::uint32_t, std::uint32_t>> code_stretches(std::uint32_t begin, std::uint32_t end, std::uint32_t limit = 0) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    std::uint32_t lo = 0, hi = 0, zeros = 0;
    bool open = false;
    const auto close = [&] {
        if (open && has_return(g_ram + lo, hi - lo)) out.emplace_back(lo, hi);
        open = false;
    };
    const std::uint32_t last = std::min<std::uint32_t>(std::max(end, limit), kRamSize);
    for (std::uint32_t a = begin; a + 4 <= last; a += 4) {
        if (a >= end && !open) break;
        std::uint32_t w;
        std::memcpy(&w, g_ram + a, 4);
        if (w) {
            if (!open) { open = true; lo = a; }
            hi = a + 4;
            zeros = 0;
        } else if (open && ++zeros >= 16) {
            close();
        }
    }
    close();
    return out;
}

// The places in [lo, hi) where a function begins: the first function (the first `addiu sp, sp, -n`, the frame of a function; lo when
// there is none) and the first word that is not zero after each return (jr ra and its delay slot). In order, without repeats.
// (lo itself is not always code: Final Fantasy X writes a few words of an effect's state in front of its code while it runs.)
std::vector<std::uint32_t> code_heads(std::uint32_t lo, std::uint32_t hi) {
    const auto word = [](std::uint32_t at) {
        std::uint32_t w;
        std::memcpy(&w, g_ram + at, 4);
        return w;
    };
    std::uint32_t first = lo;
    for (std::uint32_t a = lo; a + 4 <= hi; a += 4)
        if ((word(a) & 0xFFFF8000u) == 0x27BD8000u) {   // addiu sp, sp, -n
            first = a;
            break;
        }
    std::vector<std::uint32_t> heads{first};
    for (std::uint32_t a = lo; a + 8 <= hi; a += 4) {
        if (word(a) != 0x03E00008u) continue;   // jr ra
        std::uint32_t next = a + 8;
        while (next < hi && word(next) == 0) next += 4;
        if (next < hi && next > heads.back()) heads.push_back(next);
    }
    return heads;
}

// Every function in [lo, hi) that code_heads leaves out (start_places): a frame (addiu sp, sp, -n, n a multiple of 8 up to 64 KiB) followed
// within 6 words by a store to the stack (sw/sd/sq/swc1 x(sp)), wherever it is. Final Fantasy X, Ifrit (disc sector 502857): 0x01B022B8
// follows a tail call (j 0x118098), not a return, and is only reached through an address the code builds (lui/addiu) and hands to the
// game; no call and no pointer in memory names it, and the game stopped 3 s for it. (Taking every word after a j/jr as a start, as a
// first try did, took the data in the stretches for code: 56 509 "functions" and calls of the game's program at 0x00141414 and the like.)
std::vector<std::uint32_t> start_places(std::uint32_t lo, std::uint32_t hi) {
    const auto word = [](std::uint32_t at) {
        std::uint32_t w;
        std::memcpy(&w, g_ram + at, 4);
        return w;
    };
    std::vector<std::uint32_t> out;
    for (std::uint32_t a = lo; a + 4 <= hi; a += 4) {
        const std::uint32_t w = word(a);
        if ((w & 0xFFFF8000u) != 0x27BD8000u || (w & 7u)) continue;   // addiu sp, sp, -n
        for (std::uint32_t k = 1; k <= 6 && a + 4 * k + 4 <= hi; ++k) {
            const std::uint32_t s = word(a + 4 * k), op = s >> 26;
            if ((s >> 21 & 31u) == 29u && (op == 0x2Bu || op == 0x3Fu || op == 0x1Fu || op == 0x39u)) {   // sw / sd / sq / swc1 x(sp)
                out.push_back(a);
                break;
            }
        }
    }
    return out;
}

// What the code of a stretch is, for telling whether it is new or still being written: where its functions begin and their first two
// words. Data the game keeps in the stretch while the code runs (counters, the state of an effect) does not change it.
std::uint64_t code_signature(const std::vector<std::uint32_t> &heads) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const std::uint32_t at : heads) {
        std::uint32_t w[2];
        std::memcpy(w, g_ram + at, 8);
        for (const std::uint64_t v : {static_cast<std::uint64_t>(at), static_cast<std::uint64_t>(w[0]), static_cast<std::uint64_t>(w[1])}) {
            h = (h ^ v) * 0x100000001B3ull;
            h ^= h >> 29;
        }
    }
    return h;
}

// A program that starts in span f runs on past its end: the span takes it in (and 16 KiB more), so its tail is watched like the rest.
void grow_flat_span(State::FlatSpan &f, std::uint32_t hi) {
    constexpr std::uint32_t kUnit = recomp::kWindowUnit;
    const std::uint32_t e = std::min<std::uint32_t>(((hi + kUnit - 1) & ~(kUnit - 1)) + kUnit, kRamSize);
    if (e <= f.end || e - f.begin > 0x40000u) return;
    f.end = e;
    f.hash = 0;
    save_flat_spans();
    say("loaded programs keep their code at 0x%08X-0x%08X: a program ran on past the end of the span, watched from now on", f.begin, f.end);
}

// The first words of every function (up to 16 each, to the delay slot of its return): what the checks of a library of loaded code compare.
std::uint64_t head_words_hash(const std::vector<std::uint32_t> &heads, std::uint32_t hi) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const std::uint32_t at : heads) {
        bool after_return = false;
        for (std::uint32_t k = 0; k < 16 && at + 4 * k + 4 <= hi; ++k) {
            std::uint32_t w;
            std::memcpy(&w, g_ram + at + 4 * k, 4);
            h = (h ^ w) * 0x100000001B3ull;
            if (after_return) break;
            after_return = w == 0x03E00008u;
        }
    }
    return h;
}

// Every other frame: has a new loaded program arrived in a span? Once its memory did not change between two looks (two frames), the code
// stretches nothing serves are translated in the background.
// PS2_EE_LIVE_DUMP=<folder>: the code a look of watch_flat sends to be translated, as bg_<name>.bin (once each)
void dump_code(const std::string &name, const std::vector<std::uint8_t> &image) {
    static const std::string dir = ps2::os::env("PS2_EE_LIVE_DUMP");
    if (dir.empty()) return;
    std::error_code error;
    fs::create_directories(ps2::os::path(dir), error);
    const fs::path file = ps2::os::path(dir) / ("bg_" + name + ".bin");
    if (fs::exists(file, error)) return;
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char *>(image.data()), static_cast<std::streamsize>(image.size()));
}

void order_record(std::uint32_t lo, std::uint32_t hi);
void watch_flat() {
    for (State::FlatSpan &f : g->flat_spans) {
        if (f.end > kRamSize) continue;
        const std::uint64_t h = hash_words(g_ram + f.begin, f.end - f.begin);
        if (h == f.hash && f.handled) continue;   // nothing changed since a look that left nothing to do
        f.hash = h;
        bool pending = false;
        const std::vector<std::pair<std::uint32_t, std::uint32_t>> stretches = code_stretches(f.begin, f.end, f.begin + 0x40000u);
        if (!stretches.empty() && stretches.back().second > f.end) grow_flat_span(f, stretches.back().second);
        for (const auto &[lo, hi] : stretches) {
            // Where its functions begin (code_heads). New code is translated once its functions have stayed the same between two looks
            // (it is loaded whole by then); data the game changes in the stretch every frame does not hold it back.
            const std::vector<std::uint32_t> heads = code_heads(lo, hi);
            const std::uint64_t sig = code_signature(heads);
            std::uint64_t &last = f.code_sig[heads.front()];
            if (last != sig) {
                last = sig;
                pending = true;
                continue;
            }
            // The key holds the first words of every function (up to 16, as the checks of a library of loaded code do): two effects that
            // only share their layout and the first two words of each function are two keys (Final Fantasy X: Wakka's Dark Attack has the
            // functions of an earlier effect at the same places, was taken as seen, and stopped the game for 1.9 s).
            const std::string key = lb::hex(heads.front(), 8) + "_" + lb::hex(sig, 16) + "_" + lb::hex(head_words_hash(heads, hi), 16);
            if (g->bg_seen.count(key)) continue;
            order_record(lo, hi);
            // The functions the game calls are the first one and the ones a table of the program points at (Final Fantasy X: the table at
            // 0x01B00000 in front of the code). This code is translated unless a library of the cache or of this run serves every one of
            // those: a library of another effect of the same place could pass the check of the window (the same first words) and still
            // lack the function the game is about to run.
            std::vector<std::uint32_t> called{heads.front()};
            for (std::uint32_t a = f.begin; a + 4 <= f.end; a += 4) {
                std::uint32_t w;
                std::memcpy(&w, g_ram + a, 4);
                if (w >= lo && w < hi && (w == lo || std::binary_search(heads.begin(), heads.end(), w))) called.push_back(w);
            }
            // and every other place a function may begin (start_places): the game can reach one through an address the code builds
            const std::vector<std::uint32_t> starts = start_places(lo, hi);
            called.insert(called.end(), starts.begin(), starts.end());
            // The same image was translated in an earlier run: its library, in the cache, is what translating it again would make. Final
            // Fantasy X's battles translated the same code in every session (0x01B018B0, 0x01B05300): a pointer of the game's own blocks of
            // memory names the first word of the stretch, which is data, so the "served" test below never passed and the image was made again
            // each time (on a Steam Deck 2-7 s of compiling beside the game, in every battle of a new kind of every session). A quick library
            // from that run is made again with the normal flags, in the background.
            {
                const std::uint32_t size = std::min<std::uint32_t>(std::max<std::uint32_t>((hi - lo + 3u) & ~3u, 0x400u), kRamSize - lo);
                const std::string name = recomp::window_name(lo, g_ram + lo, size);
                if (g->whole.count(name)) {
                    g->bg_seen.insert(key);
                    const bool upgrading = std::any_of(g->active.begin(), g->active.end(), [&](const std::shared_ptr<BgJob> &j) { return j->upgrade && j->name == name; });
                    if (g->fast.count(name) && g->two_step && g->background && !upgrading && g->active.size() < kMaxActive) {
                        auto better = std::make_shared<BgJob>();
                        better->base = lo;
                        better->name = name;
                        better->image.assign(g_ram + lo, g_ram + lo + size);
                        better->frame = ps2::frame_count();
                        better->upgrade = true;
                        better->prefetch = true;
                        better->sparse = true;
                        better->text_begin = lo;
                        better->text_end = hi;
                        better->candidates = heads;
                        better->candidates.push_back(lo);
                        better->candidates.insert(better->candidates.end(), starts.begin(), starts.end());
                        std::sort(better->candidates.begin(), better->candidates.end());
                        better->candidates.erase(std::unique(better->candidates.begin(), better->candidates.end()), better->candidates.end());
                        enqueue(better);
                    }
                    if (g->verbose) say("the code at 0x%08X-0x%08X (image %s) was translated in an earlier run: taken from the cache", lo, hi, name.c_str());
                    continue;
                }
            }
            // served: all the checks of the library hold, not just the one word a call proves (has_code)
            if (ps2::has_exact_code_all(called)) {
                g->bg_seen.insert(key);
                continue;
            }
            // A library made beforehand of the program this is, part of which the game has taken for data since (dispatch.cpp,
            // adopt_with_hole): what lies in that part is not asked of it, nor a function whose first words reach into it (its start is all
            // that is left: 0x01B01328 in front of the hole at 0x01B01340), nor what lies outside the program (words that were zero in the
            // program, which the game wrote since: data; 0x01B05300 in front of the program at 0x01B056F0). If the game ever ran one of those,
            // it would be translated then. PS2_EE_LIVE_HOLES=0 turns this off.
            static const bool holes = ps2::os::env("PS2_EE_LIVE_HOLES") != "0";
            if (std::uint32_t hole_lo = 0, hole_hi = 0, module_lo = 0, module_hi = 0; holes && [&] { std::string name; const bool ok = ps2::adopt_with_hole(lo, hi, hole_lo, hole_hi, module_lo, module_hi, name);
                    if (ok && !g->bg_seen.count("hole_" + name)) { g->bg_seen.insert("hole_" + name); say("the program of library %s is in place but for 0x%08X-0x%08X, which the game took for data: served without that part", name.c_str(), hole_lo, hole_hi); }
                    return ok; }()) {
                std::vector<std::uint32_t> rest;
                for (const std::uint32_t at : called)
                    if ((at + 64 <= hole_lo || at >= hole_hi) && at >= module_lo && at < module_hi) rest.push_back(at);
                if (ps2::has_exact_code_all(rest)) {
                    g->bg_seen.insert(key);
                    continue;
                }
                if (g->verbose) {
                    std::string list;
                    std::size_t missing = 0;
                    for (const std::uint32_t at : rest)
                        if (!ps2::has_exact_code(at) && ++missing <= 12) list += " " + lb::hex(at, 8);
                    say("the code at 0x%08X-0x%08X: %zu of %zu places a function may begin are not served even so:%s", lo, hi, missing, rest.size(), list.c_str());
                }
            }
            if (g->active.size() >= kMaxActive) {   // the next look tries again
                pending = true;
                break;
            }
            g->bg_seen.insert(key);
            const std::uint32_t size = std::min<std::uint32_t>(std::max<std::uint32_t>((hi - lo + 3u) & ~3u, 0x400u), kRamSize - lo);
            // Old code under new data: a stretch that comes back again and again with a few words changed is a program's leftovers that
            // the next one writes its data over (Final Fantasy X, the boat battle with Valefor: every fourth word of 0x01B01400-0x01B01650
            // is a float the game rewrites each frame; 46 translations of the same 530 instructions in 75 s, the processor busy for
            // nothing). After two such returns it is not translated ahead any more; if the game ever runs it, the stop translates it.
            {
                State::FlatSpan::Sent &last = f.sent[lo];
                if (last.image.size() == size) {
                    std::size_t changed = 0;
                    for (std::uint32_t k = 0; k + 4 <= size; k += 4) changed += std::memcmp(&last.image[k], g_ram + lo + k, 4) != 0;
                    last.churn = changed * 20 <= size / 4 ? last.churn + 1 : 0;   // up to 5 % of the words
                } else {
                    last.churn = 0;
                }
                last.image.assign(g_ram + lo, g_ram + lo + size);
                if (last.churn >= 2) {
                    if (!last.told) say("the code at 0x%08X-0x%08X keeps coming back with a few words changed (data over old code): not translated ahead any more", lo, hi);
                    last.told = true;
                    continue;
                }
            }
            auto job = std::make_shared<BgJob>();
            job->base = lo;
            job->image.assign(g_ram + lo, g_ram + lo + size);
            job->name = recomp::window_name(lo, job->image.data(), job->image.size());
            dump_code(job->name, job->image);   // PS2_EE_LIVE_DUMP: what is translated ahead too, for comparing with the disc's programs
            dump_code("span_" + job->name, std::vector<std::uint8_t>(g_ram + f.begin, g_ram + f.end));   // and the whole place programs load to
            job->frame = ps2::frame_count();
            job->prefetch = true;
            job->sparse = true;
            job->quick = g->two_step;   // ready sooner (the same code with the normal flags follows, finish_background)
            job->urgent = true;          // the game runs it within a few tenths of a second: compilers at normal priority, as many as for a stop
            job->text_begin = lo;
            job->text_end = hi;
            // Every place a function begins is a function start for the translator (and lo, which is the first function when no frame
            // comes before it); the worker adds every pointer into the code that memory holds.
            job->candidates = heads;
            job->candidates.push_back(lo);
            job->candidates.insert(job->candidates.end(), starts.begin(), starts.end());
            std::sort(job->candidates.begin(), job->candidates.end());
            job->candidates.erase(std::unique(job->candidates.begin(), job->candidates.end()), job->candidates.end());
            if (g->verbose) say("new code of a loaded program at 0x%08X-0x%08X: translating it in the background before the game runs it", lo, hi);
            enqueue(job);
        }
        f.handled = !pending;
    }
}

// ------------------------------------------------------------------------------------------- the loaded programs, translated beforehand
// PS2_EE_LIVE_PRETRANSLATE=1 (the FFX Recomp launcher sets it once, before the first start): Final Fantasy X keeps the code of every
// spell, skill, summon, overdrive and many scenes in files of the disc packed with its own LZ (the decoders at 0x2535C0 and 0x2533F0 of
// SLUS_203.12), and unpacks each to 0x01B00000 when it needs it. Here each of those files is found on the disc, unpacked, put where the
// game puts it and translated the way watch_flat translates it when the game loads it, so that the cache serves it the first time the game
// runs it: no wait at all. Then the runner ends. pretranslated3.mark in the cache says it was done (2: with the programs that only call the game's functions, and those; 3: with every function start of each program, and the span of the programs watched from the first start) (removed when the cache is cleared).
namespace pre {

// One packed file: byte 0 the kind (1: offsets of 11 bits, 2: of 12 bits), bytes 1-4 the size unpacked, then the stream, ended by a 0.
// A byte c of the stream: c & 0x80 copies 3 + (c >> 4 & 7) bytes (kind 1: 3 + (c >> 3 & 15)) from 1 + ((c & 15) << 8 | next) back (kind
// 1: (c & 7) << 8), zeros before the start; c < 0x7E: c bytes as they are; 0x7E: the next byte n + 4 times the byte after it; 0x7F: a
// 16-bit count (low byte first) and the byte to repeat.
bool unpack(const std::uint8_t *p, std::size_t avail, std::vector<std::uint8_t> &out) {
    const int kind = p[0];
    std::uint32_t size;
    std::memcpy(&size, p + 1, 4);
    out.clear();
    out.reserve(size);
    std::size_t i = 5;
    const auto next = [&](int &v) {
        if (i >= avail) return false;
        v = p[i++];
        return true;
    };
    for (;;) {
        int c;
        if (!next(c)) return false;
        if (c & 0x80) {
            int lo;
            if (!next(lo)) return false;
            const int len = kind == 2 ? ((c >> 4) & 7) + 3 : ((c >> 3) & 15) + 3;
            const std::size_t back = static_cast<std::size_t>(kind == 2 ? (((c & 15) << 8) | lo) : (((c & 7) << 8) | lo)) + 1;
            for (int k = 0; k < len; ++k) out.push_back(out.size() >= back ? out[out.size() - back] : 0);
        } else if (c == 0) {
            break;
        } else if (c < 0x7E) {
            for (int k = 0; k < c; ++k) {
                int b;
                if (!next(b)) return false;
                out.push_back(static_cast<std::uint8_t>(b));
            }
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

constexpr std::uint32_t kBase = 0x01B00000;   // where the game unpacks them

// Code for kBase: calls into 0x01B00000-0x01C00000 and returns, four or more of each; or, for a program whose functions only call the
// game's own (Final Fantasy X: 37 effects on the disc, one of them a 4 s stop in Kilika at 0x01B007B0), the table of pointers into
// itself that such a program starts with, a function prologue (addiu sp, sp, -n) and a return.
bool holds_code(const std::vector<std::uint8_t> &m) {
    int jal = 0, jr = 0, prologues = 0, table = 0;
    for (std::size_t k = 0; k + 4 <= m.size(); k += 4) {
        std::uint32_t w;
        std::memcpy(&w, &m[k], 4);
        if ((w >> 26) == 3) {
            const std::uint32_t t = (w & 0x3FFFFFFu) << 2;
            jal += t >= kBase && t < 0x01C00000u;
        }
        jr += w == 0x03E00008u;
        prologues += (w >> 16) == 0x27BDu && static_cast<std::int16_t>(w & 0xFFFFu) < 0;
        if (k < 0x200 && w >= kBase && w < kBase + m.size() && !(w & 3u)) ++table;
    }
    return (jal >= 4 && jr >= 4) || (table >= 1 && prologues >= 1 && jr >= 1);
}

// Every packed file that starts on a sector of the disc, unpacks to the size it says and holds code for kBase (a few seconds: the whole
// disc is read once, in 64 MiB pieces). The same program twice counts once.
// PS2_PRE_FIND=<file> (diagnostics): 32-byte pieces of code (the file holds one after another) looked for on the disc, as they are and
// inside every packed file (whatever it holds): where code the game runs comes from, when the programs found here do not have it.
std::vector<std::vector<std::uint8_t>> needles() {
    std::vector<std::vector<std::uint8_t>> out;
    const std::string path = ps2::os::env("PS2_PRE_FIND");
    if (path.empty()) return out;
    std::ifstream in(ps2::os::path(path), std::ios::binary);
    std::vector<std::uint8_t> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (std::size_t k = 0; k + 32 <= all.size(); k += 32) out.emplace_back(all.begin() + static_cast<std::ptrdiff_t>(k), all.begin() + static_cast<std::ptrdiff_t>(k + 32));
    return out;
}

std::vector<std::vector<std::uint8_t>> find_programs() {
    std::vector<std::vector<std::uint8_t>> found;
    std::set<std::uint64_t> seen;
    static const std::vector<std::vector<std::uint8_t>> look_for = needles();
    const std::uint64_t sectors = ps2::disc::sector_count();
    constexpr std::uint32_t kPiece = 32768;          // sectors read at a time (64 MiB)
    constexpr std::uint32_t kLongest = 12288;        // a packed file is read whole when it starts in the first part of a piece (24 MiB)
    std::vector<std::uint8_t> piece(static_cast<std::size_t>(kPiece) * ps2::disc::kSector);
    std::vector<std::uint8_t> out;
    for (std::uint64_t first = 0; first < sectors; first += kPiece - kLongest) {
        const std::uint32_t count = static_cast<std::uint32_t>(std::min<std::uint64_t>(kPiece, sectors - first));
        if (!ps2::disc::read(static_cast<std::uint32_t>(first), count, piece.data())) break;
        const std::uint32_t scan = first + count >= sectors ? count : kPiece - kLongest;
        for (std::size_t n = 0; n < look_for.size(); ++n) {   // as they are on the disc
            const std::uint8_t *end = piece.data() + static_cast<std::size_t>(scan) * ps2::disc::kSector;
            for (const std::uint8_t *at = piece.data(); (at = std::search(at, end, look_for[n].begin(), look_for[n].end())) != end; ++at)
                say("[find] piece %zu as it is on the disc: sector %llu + 0x%X", n, static_cast<unsigned long long>(first + static_cast<std::uint64_t>(at - piece.data()) / ps2::disc::kSector),
                    static_cast<unsigned>(static_cast<std::uint64_t>(at - piece.data()) % ps2::disc::kSector));
        }
        for (std::uint32_t s = 0; s < scan; ++s) {
            const std::uint8_t *p = piece.data() + static_cast<std::size_t>(s) * ps2::disc::kSector;
            if (p[0] != 1 && p[0] != 2) continue;
            std::uint32_t size;
            std::memcpy(&size, p + 1, 4);
            if (size < 1024 || size > (16u << 20)) continue;
            const std::size_t avail = static_cast<std::size_t>(count - s) * ps2::disc::kSector;
            if (!unpack(p, avail, out)) continue;
            if (!look_for.empty()) {   // PS2_PRE_DUMP_SECTORS=a,b,...: those packed files unpacked, into PS2_EE_LIVE_DUMP (diagnostics)
                static const std::string sectors_wanted = "," + ps2::os::env("PS2_PRE_DUMP_SECTORS") + ",";
                if (sectors_wanted.find("," + std::to_string(first + s) + ",") != std::string::npos)
                    dump_code("sector" + std::to_string(first + s), out);
            }
            for (std::size_t n = 0; n < look_for.size(); ++n)
                if (const auto at = std::search(out.begin(), out.end(), look_for[n].begin(), look_for[n].end()); at != out.end())
                    say("[find] piece %zu in the packed file at sector %llu (type %u, %zu bytes): at +0x%zX, holds_code %d", n, static_cast<unsigned long long>(first + s),
                        static_cast<unsigned>(p[0]), out.size(), static_cast<std::size_t>(at - out.begin()), holds_code(out) ? 1 : 0);
            if (!holds_code(out)) continue;
            if (seen.insert(lb::fnv(0xCBF29CE484222325ull, out.data(), out.size())).second) found.push_back(out);
        }
        if (first + count >= sectors) break;
    }
    return found;
}

}  // namespace pre

// PS2_PRE_ORDER_RECORD=<file> (to make the order PS2_EE_LIVE_PRE_ORDER reads): each time new code settles in the span of loaded
// programs, the program of the disc that is in memory there (the one whose words match best, at least 75%: the game may have taken up to a quarter of it for data, adopt_with_hole) is written once, with the
// game's story counter (Final Fantasy X: u16 at 0x31A0BC, PS2_PRE_ORDER_STORY changes the address) and the frame: "<hash> <story> <frame>".
void order_record(std::uint32_t lo, std::uint32_t hi) {
    static const std::string path = ps2::os::env("PS2_PRE_ORDER_RECORD");
    if (path.empty() || !ps2::disc::is_open()) return;
    static std::vector<std::vector<std::uint8_t>> programs;
    static std::vector<std::uint64_t> hashes;
    static std::set<std::uint64_t> written;
    static std::FILE *out = nullptr;
    if (!out) {
        out = std::fopen(path.c_str(), "a");
        if (!out) return;
        programs = pre::find_programs();
        for (const auto &m : programs) hashes.push_back(lb::fnv(0xCBF29CE484222325ull, m.data(), m.size()));
        say("[order] %zu programs of the disc to look for", programs.size());
    }
    (void)lo; (void)hi;
    std::size_t best = programs.size();
    double best_share = 0;
    for (std::size_t k = 0; k < programs.size(); ++k) {
        const auto &m = programs[k];
        if (pre::kBase + m.size() > kRamSize || m.size() < 64) continue;
        std::size_t same = 0, words = m.size() / 4;
        const std::uint32_t *a = reinterpret_cast<const std::uint32_t *>(m.data());
        const std::uint32_t *b = reinterpret_cast<const std::uint32_t *>(g_ram + pre::kBase);
        for (std::size_t w = 0; w < words; ++w) same += a[w] == b[w];
        const double share = static_cast<double>(same) / static_cast<double>(words);
        if (share > best_share) best_share = share, best = k;
    }
    if (best == programs.size() || best_share < 0.75 || !written.insert(hashes[best]).second) return;
    static const std::uint32_t story_at = [] { const std::string v = ps2::os::env("PS2_PRE_ORDER_STORY"); return v.empty() ? 0x31A0BCu : static_cast<std::uint32_t>(std::strtoul(v.c_str(), nullptr, 16)); }();
    std::uint16_t story = 0;
    std::memcpy(&story, g_ram + story_at, 2);
    std::fprintf(out, "%016llx %u %llu\n", static_cast<unsigned long long>(hashes[best]), story, static_cast<unsigned long long>(ps2::frame_count()));
    std::fflush(out);
    say("[order] program %016llx in memory (%.0f%% of its words), story %u", static_cast<unsigned long long>(hashes[best]), best_share * 100, story);
}

void pretranslate() {
    if (!ps2::os::env("PS2_PRE_FIND").empty() && ps2::disc::is_open()) {   // only the search (find_programs says what it finds)
        const std::size_t programs = pre::find_programs().size();
        say("[find] done: %zu programs with code for 0x01B00000 on the disc", programs);
        return;
    }
    const fs::path mark = g->cache / "pretranslated3.mark";
    std::error_code error;
    if (fs::exists(mark, error)) {
        say("the programs on the disc were translated already (%s)", ps2::os::utf8(mark).c_str());
        return;
    }
    if (!ps2::disc::is_open()) {
        say("no disc: nothing to translate beforehand");
        return;
    }
    const auto began = Clock::now();
    const std::vector<std::vector<std::uint8_t>> programs = pre::find_programs();
    say("%zu programs for 0x%08X found on the disc in %.1f s: translating them", programs.size(), pre::kBase, lb::seconds_since(began));
    // PS2_EE_LIVE_PRE_ORDER=<file>: the order to translate them in, one program a line (the FNV-1a of its unpacked bytes, 16 hex
    // digits, as "[pretranslate] program <n> <hash>" says), the first ones the game needs first; the rest follow in the disc's order.
    std::vector<std::size_t> order(programs.size());
    for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
    {
        std::vector<std::uint64_t> hashes(programs.size());
        for (std::size_t k = 0; k < programs.size(); ++k) hashes[k] = lb::fnv(0xCBF29CE484222325ull, programs[k].data(), programs[k].size());
        if (const std::string path = ps2::os::env("PS2_EE_LIVE_PRE_ORDER"); !path.empty()) {
            std::map<std::uint64_t, std::size_t> rank;
            std::ifstream in(ps2::os::path(path));
            std::string line;
            while (std::getline(in, line))
                if (line.size() >= 16 && line[0] != '#') rank.emplace(std::strtoull(line.substr(0, 16).c_str(), nullptr, 16), rank.size());
            std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
                const auto ra = rank.find(hashes[a]), rb = rank.find(hashes[b]);
                return (ra == rank.end() ? rank.size() : ra->second) < (rb == rank.end() ? rank.size() : rb->second);
            });
            say("translating them in the order of %s (%zu programs named there)", path.c_str(), rank.size());
        }
        if (g->verbose)
            for (std::size_t k = 0; k < programs.size(); ++k) std::fprintf(stderr, "[pretranslate] program %zu %016llx\n", k, static_cast<unsigned long long>(hashes[k]));
    }
    const fs::path progress = g->cache / "pre-progress.txt";   // beside the game: how far it is, for the game's corner ("Compiling effects 120/563")
    const auto tell = [&](std::size_t done) {
        if (!g->pre_bg) return;
        std::ofstream(progress, std::ios::trunc) << done << " " << programs.size() << "\n";
    };
    tell(0);
    std::fprintf(stderr, "[pretranslate] 0/%zu\n", programs.size());
    std::size_t stretches = 0, served = 0, made = 0, previous = 0;
    std::uint32_t span_lo = 0xFFFFFFFFu, span_hi = 0;   // where the code of all of them lies: watched in the game from the start
    // As many builds at a time as the processor has threads (up to 16), each with at most 2 compiler processes: most programs are one or
    // two small files, so one build at a time (two workers) kept a 16-thread processor about a third busy, and an 8-core one under Wine
    // with a hard disk took 20 minutes.
    std::size_t parallel = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 2, 16);
    if (g->pre_bg) {   // beside the game: one build at a time (PS2_EE_LIVE_PRE_JOBS changes it), below normal priority
        parallel = 1;
        if (const std::string v = ps2::os::env("PS2_EE_LIVE_PRE_JOBS"); !v.empty()) parallel = std::clamp<std::size_t>(std::strtoul(v.c_str(), nullptr, 10), 1, 16);
    }
    // Beside the game, the game says how fast (host window.cpp, set_pace: pre-pace.txt beside the progress): "fast" while it waits (the start's
    // screen, the quick menu), every processor; "hold" while the graphics card's own programs are being compiled on a small processor, none
    // (a Steam Deck's processor and graphics share one budget of power: both at once, and the game ran at 35 of its 50 pictures, 28/12).
    const std::size_t most = g->pre_bg ? std::clamp<std::size_t>(std::thread::hardware_concurrency(), 2, 16) : parallel;
    const fs::path pace_file = g->cache / "pre-pace.txt";
    const auto pace = [&]() -> int {   // 0 as usual, 1 fast, 2 hold
        static Clock::time_point looked{};
        static int now = 0;
        if (!g->pre_bg || lb::seconds_since(looked) < 0.25) return now;
        looked = Clock::now();
        std::string word;
        if (std::ifstream in(pace_file); in) in >> word;
        const int then = std::exchange(now, word == "fast" ? 1 : word == "hold" ? 2 : 0);
        if (now != then && g->verbose) say("compiling beforehand: the game asks for %s", now == 1 ? "all of it" : now == 2 ? "a pause" : "the usual pace");
        return now;
    };
    g->pretranslating = true;
    {
        std::lock_guard lock(g->mutex);
        if (!g->worker_started) {
            g->worker_started = true;
            g->workers = 2;
            std::thread(worker_main, true).detach();
            std::thread(worker_main, false).detach();
        }
        for (; g->workers < most; ++g->workers) std::thread(worker_main, true).detach();
    }
    const auto max_active = [&]() -> std::size_t { return !g->pre_bg ? std::max(kMaxActive, parallel + 2) : pace() == 1 ? most + 2 : parallel + 1; };
    say("compiling beforehand: %zu builds at a time", parallel);
    g_pre_stats = {};
    const auto drain = [&](bool all) {
        const auto wait_began = Clock::now();
        while (all ? !g->active.empty() : pace() == 2 || g->active.size() > max_active() - 1) {
            if (g->done_count.load()) take_finished();
            else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        g_pre_stats.wait += lb::seconds_since(wait_began);
    };
    for (std::size_t step = 0; step < programs.size(); ++step) {
        const std::size_t k = order[step];
        const std::vector<std::uint8_t> &m = programs[k];
        tell(step);
        if (pre::kBase + m.size() > kRamSize) continue;
        std::memset(g_ram + pre::kBase, 0, previous);
        std::memcpy(g_ram + pre::kBase, m.data(), m.size());
        previous = m.size();
        const std::uint32_t end = pre::kBase + static_cast<std::uint32_t>(m.size());
        for (const auto &[lo, hi] : code_stretches(pre::kBase, end)) {
            ++stretches;
            const std::vector<std::uint32_t> heads = code_heads(lo, hi);
            const std::vector<std::uint32_t> starts = start_places(lo, hi);
            if (!ps2::os::env("PS2_EE_LIVE_DUMP").empty()) {   // the disc's code, to compare with what the game has in memory (bg_*)
                const std::vector<std::uint8_t> code(g_ram + lo, g_ram + hi);
                dump_code("pre" + std::to_string(k) + "_" + recomp::window_name(lo, code.data(), code.size()), code);
            }
            span_lo = std::min(span_lo, lo);
            span_hi = std::max(span_hi, hi);
            // as watch_flat: the first function, the ones a table of the program points at, and every other place a function may begin
            std::vector<std::uint32_t> called{heads.front()};
            called.insert(called.end(), starts.begin(), starts.end());
            std::vector<std::uint32_t> pointers;
            for (std::uint32_t a = pre::kBase; a + 4 <= end; a += 4) {
                std::uint32_t w;
                std::memcpy(&w, g_ram + a, 4);
                if (w >= lo && w < hi && !(w & 3u)) {
                    pointers.push_back(w);
                    if (w == lo || std::binary_search(heads.begin(), heads.end(), w)) called.push_back(w);
                }
            }
            take_finished();   // libraries made meanwhile serve the same code in later programs
            if (ps2::has_exact_code_all(called)) {
                ++served;
                // Served by the cache already (made before the calls were looked at): the calls of its code out of itself come from the
                // translator, as for a build (not from words that look like a jal: the data around the code made a thousand of those).
                if (!g->calls_known) {
                    recomp::LiveRequest request;
                    request.base = lo;
                    const std::uint32_t size = std::min<std::uint32_t>(std::max<std::uint32_t>((hi - lo + 3u) & ~3u, 0x400u), kRamSize - lo);
                    request.image.assign(g_ram + lo, g_ram + lo + size);
                    request.name = recomp::window_name(lo, request.image.data(), request.image.size());
                    request.focused = false;
                    request.sparse_checks = true;
                    request.candidates = heads;
                    request.candidates.push_back(lo);
                    request.candidates.insert(request.candidates.end(), starts.begin(), starts.end());
                    request.candidates.insert(request.candidates.end(), pointers.begin(), pointers.end());
                    std::sort(request.candidates.begin(), request.candidates.end());
                    request.candidates.erase(std::unique(request.candidates.begin(), request.candidates.end()), request.candidates.end());
                    request.text_begin = lo;
                    request.text_end = hi;
                    request.prefix = "m_calls_";
                    request.stamp = g->stamp;
                    const fs::path dir = g->cache / "work-calls";
                    std::error_code gone;
                    fs::remove_all(dir, gone);
                    fs::create_directories(dir, gone);
                    recomp::LiveResult result;
                    const auto calls_began = Clock::now();
                    {
                        std::lock_guard lock(g->generate_mutex);
                        result = recomp::generate_live(request, dir);
                    }
                    g_pre_stats.calls += lb::seconds_since(calls_began);
                    fs::remove_all(dir, gone);
                    if (result.ok) g->program_calls.insert(result.calls_out.begin(), result.calls_out.end());
                }
                continue;
            }
            drain(false);
            const std::uint32_t size = std::min<std::uint32_t>(std::max<std::uint32_t>((hi - lo + 3u) & ~3u, 0x400u), kRamSize - lo);
            auto job = std::make_shared<BgJob>();
            job->base = lo;
            job->image.assign(g_ram + lo, g_ram + lo + size);
            job->name = recomp::window_name(lo, job->image.data(), job->image.size());
            job->prefetch = true;
            job->pre = true;
            job->sparse = true;
            job->urgent = !g->pre_bg;   // nothing else runs: every processor (beside the game: below normal priority)
            job->text_begin = lo;
            job->text_end = hi;
            job->candidates = heads;
            job->candidates.push_back(lo);
            job->candidates.insert(job->candidates.end(), starts.begin(), starts.end());
            job->candidates.insert(job->candidates.end(), pointers.begin(), pointers.end());
            std::sort(job->candidates.begin(), job->candidates.end());
            job->candidates.erase(std::unique(job->candidates.begin(), job->candidates.end()), job->candidates.end());
            enqueue(job);
            ++made;
        }
        std::fprintf(stderr, "[pretranslate] %zu/%zu\n", step + 1, programs.size());
    }
    drain(true);
    tell(programs.size());
    // Check: every place a function of these programs may begin is served now, with all its checks (the miss of a function that only an
    // address built by the code names is what stopped Final Fantasy X for 3 s at Ifrit's summon).
    {
        std::size_t starts_all = 0, unserved = 0;
        std::string list;
        previous = 0;
        for (const std::vector<std::uint8_t> &m : programs) {
            if (pre::kBase + m.size() > kRamSize) continue;
            std::memset(g_ram + pre::kBase, 0, previous);
            std::memcpy(g_ram + pre::kBase, m.data(), m.size());
            previous = m.size();
            for (const auto &[lo, hi] : code_stretches(pre::kBase, pre::kBase + static_cast<std::uint32_t>(m.size()))) {
                const std::vector<std::uint32_t> all = start_places(lo, hi);
                for (const std::uint32_t at : all) {
                    ++starts_all;
                    if (ps2::has_exact_code(at)) continue;
                    ++unserved;
                    if (unserved <= 16) list += " " + lb::hex(at, 8);
                }
            }
        }
        std::memset(g_ram + pre::kBase, 0, previous);
        say("check: %zu functions with a frame in these programs, %zu of them not served:%s", starts_all, unserved, list.c_str());
    }
    // The game loads these programs at kBase: that memory is watched from the first start (flat-spans.txt), so a program that is not on
    // the disc in this form is translated in the background as soon as the game loads it, not when the game first jumps into it.
    if (span_hi > span_lo) learn_flat_span(span_lo, std::min<std::uint32_t>(span_hi, span_lo + 0x38000u));
    // The functions of the game's own program that these programs call and the build does not have (an effect that only calls the game's
    // functions: Kilika, 0x01B007B0, stopped 1.9 s for one of them after its own 2 s): translated now as well, from the program's file.
    if (!g->program_calls.empty()) {
        try {
            const recomp::Image elf = recomp::Image::load(g->program);
            for (const recomp::Segment &seg : elf.segments())
                if (seg.address < kRamSize && !seg.bytes.empty())
                    std::memcpy(g_ram + seg.address, seg.bytes.data(), std::min<std::size_t>(seg.bytes.size(), kRamSize - seg.address));
            const std::vector<std::uint32_t> calls(g->program_calls.begin(), g->program_calls.end());
            std::size_t missing = 0, own = 0;
            std::string list;
            for (const std::uint32_t t : calls) {
                const bool in_program = std::any_of(g->segments.begin(), g->segments.end(), [t](const auto &seg) { return t - seg.first < seg.second; });
                own += in_program;
                if (in_program && !ps2::has_code(t)) {
                    ++missing;
                    if (missing <= 24) list += " " + lb::hex(t, 8);
                }
            }
            say("the programs call %zu places outside themselves, %zu in the game's own program, %zu of those not in the build:%s", calls.size(), own, missing, list.c_str());
            const auto calls_began = Clock::now();
            if (missing) translate_program_calls(calls);
            say("functions of the game's program translated beforehand in %.1f s", lb::seconds_since(calls_began));
        } catch (const std::exception &e) {
            say("the calls of the programs into the game's own were not translated: %s", e.what());
        }
    }
    g->pretranslating = false;
    // work folders a build could not remove (a file still held, by the virus scanner for one, when it tried): again now, once all is done
    for (int attempt = 0; attempt < 3 && !g->keep_work && !g->pre_bg; ++attempt) {
        std::size_t left = 0;
        for (const auto &e : fs::directory_iterator(g->cache, error))
            if (e.is_directory() && ps2::os::utf8(e.path().filename()).rfind("work-", 0) == 0) {
                std::error_code gone;
                fs::remove_all(e.path(), gone);
                if (gone) ++left;
            }
        if (!left) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (g->pre_bg) fs::remove(progress, error), fs::remove(pace_file, error);
    std::ofstream(mark) << programs.size() << " programs, " << stretches << " stretches of code: " << made << " translated, " << served << " served already\n";
    say("translated beforehand: %zu programs from the disc, %zu stretches of code, %zu translated now and %zu served already, in %.0f s", programs.size(), stretches, made, served, lb::seconds_since(began));
    {
        const PreStats &t = g_pre_stats;
        const double n = t.builds ? static_cast<double>(t.builds) : 1.0;
        say("beforehand, where the time went: %zu builds of %zu files, %zu at a time; summed over the builds: translate %.1f s, compile %.1f s, link %.1f s, whole builds %.1f s (%.2f s each: translate %.3f, compile %.3f, link %.3f), processor time of the compilers %.1f s (Windows); "
            "on this thread: loading the libraries %.1f s, waiting for a free build %.1f s, the calls of programs served already %.1f s",
            t.builds, t.files, parallel, t.generate, t.compile, t.link, t.build, t.build / n, t.generate / n, t.compile / n, t.link / n, t.cpu, t.load, t.wait, t.calls);
    }
}

// The game runs code of a loaded program that is being translated in the background: wait for that instead of starting over.
bool use_prefetch(std::uint32_t pc) {
    std::shared_ptr<BgJob> job;
    for (const std::shared_ptr<BgJob> &candidate : g->active)
        if (candidate->prefetch && !candidate->upgrade && pc - candidate->text_begin < candidate->text_end - candidate->text_begin)
            job = candidate;   // (the library checks the first words of its functions when the game enters them)
    if (!job) return false;
    if (job->state == kQueued) {   // waiting behind other builds: move it to the front
        std::lock_guard lock(g->mutex);
        const auto at = std::find(g->queue.begin(), g->queue.end(), job);
        if (at != g->queue.end() && at != g->queue.begin()) {
            g->queue.erase(at);
            g->queue.push_front(job);
        }
    }
    job->urgent = true;
    const auto began = Clock::now();
    while (job->state.load() == kQueued || job->state.load() == kRunning) {
        if (ps2::g_options.keep_alive) ps2::g_options.keep_alive();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    take_finished();
    if (!ps2::has_code(pc)) return false;
    ++g->prefetch_hits;
    say("no translated code at 0x%08X: the background translation of this loaded program was under way, the game waited %.2f s for the rest of it", pc, lb::seconds_since(began));
    return true;
}

// PS2_EE_LIVE_DUMP=<folder> (diagnostics): the image of every loaded program the game stops in is written there (<name>.bin, once), and from
// then on the 4 MiB from its base are looked at every 30 frames: a line says how many of the 16 KiB units changed since the last look.
// For the study of how long a loaded program sits in memory before it runs, and whether its code or only data around it changes.
struct DumpWatch {
    std::uint32_t base = 0;
    std::vector<std::uint64_t> units;
};
std::vector<DumpWatch> g_dump_watch;
std::uint32_t g_dump_tick = 0;

const std::string &dump_dir() {
    static const std::string dir = ps2::os::env("PS2_EE_LIVE_DUMP");
    return dir;
}

void dump_flat(std::uint32_t pc, std::uint32_t base, const std::vector<std::uint8_t> &image, const std::string &name) {
    if (dump_dir().empty()) return;
    std::error_code error;
    fs::create_directories(ps2::os::path(dump_dir()), error);
    const fs::path file = ps2::os::path(dump_dir()) / (name + ".bin");
    if (!fs::exists(file, error)) {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char *>(image.data()), static_cast<std::streamsize>(image.size()));
    }
    say("[dump] frame %llu: stop at 0x%08X in the loaded program at 0x%08X (%zu KiB, image %s) written to %s", static_cast<unsigned long long>(ps2::frame_count()), pc, base,
        image.size() / 1024, name.c_str(), ps2::os::utf8(file).c_str());
    for (const DumpWatch &d : g_dump_watch)
        if (d.base == base) return;
    g_dump_watch.push_back({base, {}});
}

void dump_look() {
    if (dump_dir().empty() || g_dump_watch.empty() || ++g_dump_tick < 30) return;
    g_dump_tick = 0;
    constexpr std::uint32_t kSpan = 0x400000u;
    for (DumpWatch &d : g_dump_watch) {
        if (d.base >= kRamSize) continue;
        const std::uint32_t span = std::min<std::uint32_t>(kSpan, kRamSize - d.base);
        std::vector<std::uint64_t> now = unit_hashes(g_ram + d.base, span);
        std::size_t changed = 0, code_units = 0, first = now.size();
        for (std::size_t i = 0; i < now.size(); ++i) {
            if (i < d.units.size() && d.units[i] != now[i]) {
                ++changed;
                first = std::min(first, i);
            }
            if (has_return(g_ram + d.base + i * recomp::kWindowUnit, recomp::kWindowUnit)) ++code_units;
        }
        if (!d.units.empty() && changed)
            say("[dump] frame %llu: loaded program at 0x%08X: %zu of %zu units of 16 KiB changed since the last look (the first at 0x%08X); %zu units hold code",
                static_cast<unsigned long long>(ps2::frame_count()), d.base, changed, now.size(), d.base + static_cast<std::uint32_t>(first * recomp::kWindowUnit), code_units);
        d.units = std::move(now);
    }
}

}  // namespace

void frame_tick() {
    if (!g || !g->ready) return;
    dump_look();
    if (!g->background) return;
    if (g->done_count.load()) take_finished();
    if (!g->flat_spans.empty() && ++g->flat_tick >= 1) {   // every frame: a few KiB, and the game runs new code a few tenths of a second after loading it
        g->flat_tick = 0;
        watch_flat();
    }
    if (++g->tick < kWatchEvery) return;
    g->tick = 0;
    watch_windows();
}

void start(const std::string &program, const std::string &cache, const std::string &game_dir) {
    const auto elf = read_file(ps2::os::path(program));
    start(elf, cache, game_dir);
}

void start(std::span<const std::uint8_t> program, const std::string &cache, const std::string &game_dir) {
    if (g || cache.empty()) return;
    g = new State;
    g->program.assign(program.begin(), program.end());
    g->cache = ps2::os::path(cache);
    g->game_dir = ps2::os::path(game_dir);
    const auto &elf = g->program;
    g->windows = recomp::code_windows(elf);
    g->segments = recomp::code_segments(elf);
    g->file_segments = recomp::file_segments(elf);
    if (elf.empty()) return;  // the program cannot be read (the runner will say so): nothing to translate for

    // PS2_EE_LIVE_OPT=-O0 .. -O3 chooses the optimisation level of the libraries; the game waits while one is made, so a quick compile
    // beats fast code (docs/ee-live.md has the measurements).
    std::string opt = "-O1";
    if (const std::string v = ps2::os::env("PS2_EE_LIVE_OPT"); !v.empty()) opt = v;
    g->flags = lb::compile_flags(opt);
    // PS2_EE_LIVE_PRE_OPT=<options> (tests; words with spaces between) are those of the programs translated beforehand. Not in the stamp: what is there already stays in use. At -O0 the 563 of Final Fantasy X
    // take 38 s in place of 109 (32 threads), and most fights run as fast, but the last seconds of Ixion's and Ifrit's summons at half the speed (130 pictures a second against 240, 8 threads, 30/12).
    g->pre_flags = g->flags;
    if (std::istringstream words(ps2::os::env("PS2_EE_LIVE_PRE_OPT")); words >> std::ws && !words.eof()) {
        std::string word;
        words >> word;
        g->pre_flags = lb::compile_flags(word);
        while (words >> word) g->pre_flags.push_back(word);
    }
    // PS2_EE_LIVE_QUICK=<level> is the level of the first translation of a window, the one the game waits for (default -O0: about half the
    // compile time, code a few percent slower); it is followed by the same translation at the PS2_EE_LIVE_OPT level in the background.
    // PS2_EE_LIVE_QUICK=off waits for a build at the normal level.
    std::string quick = "-O0";
    if (const std::string v = ps2::os::env("PS2_EE_LIVE_QUICK"); !v.empty()) quick = v;
    g->quick_flags = lb::compile_flags(quick == "off" ? opt : quick);
    g->two_step = quick != "off" && g->quick_flags != g->flags;
    g->keep_work = !ps2::os::env("PS2_EE_LIVE_KEEP").empty();
    if (const std::string v = ps2::os::env("PS2_EE_LIVE_PRE_BG"); !v.empty() && v != "0") g->pre_bg = true;
    g->jobs = std::clamp<std::size_t>(std::thread::hardware_concurrency() * 3 / 4, 2, 9);   // a build in the background: most of the machine, below normal priority
    g->jobs_now = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 2, 16);   // the game is paused while this runs: all of it
    if (const std::string v = ps2::os::env("PS2_EE_LIVE_JOBS"); !v.empty()) g->jobs = g->jobs_now = std::clamp<std::size_t>(std::strtoul(v.c_str(), nullptr, 10), 1, 16);

    // The stamp says which libraries this runner may load: the translator, the headers, the flags and the program they were made for.
    std::uint64_t h = 0xCBF29CE484222325ull;
    h = lb::fnv(h, kGeneratorVersion, std::strlen(kGeneratorVersion));
    for (const char *text : {kLiveHdrCpu, kLiveHdrFpu, kLiveHdrVu, kLiveHdrMemory, kLiveHdrMmi, kLiveHdrGenerated, kLiveHdrEeLiveAbi})
        h = lb::fnv(h, text, std::strlen(text));
    for (const std::string &f : g->flags)
        if (f.rfind("-O", 0) != 0) h = lb::fnv(h, f.data(), f.size() + 1);   // the level of optimisation does not change what a library computes
    h = lb::fnv(h, elf.data(), elf.size());
    const std::size_t layout = sizeof(Cpu);
    h = lb::fnv(h, &layout, sizeof layout);
    g->stamp = h;

    // What earlier runs left: load it now, and clear out what another version made.
    std::size_t modules = 0, files = 0;
    std::error_code error;
    if (fs::is_directory(g->cache, error)) {
        const std::string mine = lb::hex(g->stamp >> 32, 8);
        std::vector<fs::path> libraries;
        for (const auto &e : fs::directory_iterator(g->cache, error)) {
            std::string prefix;
            const std::string file = ps2::os::utf8(e.path().filename());
            if (e.is_regular_file() && file.size() > 18 && file.ends_with(".mark") && file.compare(8, 7, "-whole-") == 0) {
                if (file.compare(0, 8, mine) == 0) {
                    const std::string name = file.substr(15, file.size() - 20);
                    g->whole.insert(name);
                    if (std::ifstream in(e.path()); in && in.get() == 'f') g->fast.insert(name);   // "fast": only a quick library so far
                } else {
                    fs::remove(e.path(), error);
                }
            } else if (e.is_regular_file() && is_cache_library(e.path(), prefix)) {
                if (prefix == mine) libraries.push_back(e.path());
                else {
                    fs::remove(e.path(), error);
                    fs::remove(g->cache / "pretranslated3.mark", error);   // what was translated beforehand is gone with them
                }
            } else if (e.is_directory() && ps2::os::utf8(e.path().filename()).rfind("work-", 0) == 0) {
                if (!g->pre_bg) fs::remove_all(e.path(), error);  // a build the last run did not finish (not while the game runs beside: its own)
            }
        }
        std::sort(libraries.begin(), libraries.end());
        for (const fs::path &p : libraries) {
            // A quick library has a q after the dash; it runs only where no better one of the same content has the function.
            const std::string name = ps2::os::utf8(p.filename());
            if (load_library(p, modules, name.find('q', 9) == std::string::npos ? 1 : 0)) ++files;
            else fs::remove(p, error);
        }
    }
    if (files) say("loaded %zu translated code windows from %zu files in %s", modules, files, cache.c_str());
    else fs::remove(g->cache / "pretranslated3.mark", error);

    g->compiler = lb::find_compiler();
    if (g->compiler.empty()) {
        say("no C++ compiler found (PS2_VU_CXX names one, or put one in a compiler folder next to the runner): code the build does not have stops the game");
        return;
    }
    lb::use_environment();
    // PS2_EE_LIVE_BG=0 switches off the translation of settled windows in the background (frame_tick): only misses are translated then.
    const std::string bg = ps2::os::env("PS2_EE_LIVE_BG");
    g->background = bg != "0" && bg != "off";
    g->verbose = !ps2::os::env("PS2_EE_LIVE_VERBOSE").empty();
    g->watch.assign(g->windows.size(), Watch{});
    load_flat_spans();
    for (const State::FlatSpan &f : g->flat_spans) say("loaded programs keep their code at 0x%08X-0x%08X (flat-spans.txt): new code there is translated before the game runs it", f.begin, f.end);
    if (g->background) std::atexit([] { quit_worker(); });   // a build in progress ends with the program; the line of numbers is said
    g->ready = true;
    say("translating code the build does not have while the game runs%s, with %s, into %s", g->background ? " (windows that settle are translated in the background)" : "", ps2::os::utf8(g->compiler).c_str(), cache.c_str());
    if (const std::string v = ps2::os::env("PS2_EE_LIVE_RESCAN"); !v.empty() && v != "0" && ps2::os::env("PS2_EE_LIVE_PRETRANSLATE").empty()) {
        std::thread(rescan_main).detach();
        say("libraries that another process adds to the cache are loaded while the game runs");
    }
    if (const std::string v = ps2::os::env("PS2_EE_LIVE_PRETRANSLATE"); !v.empty() && v != "0") {
        pretranslate();
        std::fflush(stderr);
        std::exit(0);   // (atexit: quit_worker)
    }
}

bool active() { return g && g->ready; }

constexpr std::uint32_t kLoadedCap = 0x400000;   // the longest run of memory taken as a loaded program (loaded_run) or as the image of a segment

// Code the game read from the disc into memory that its executable never mentions (Tekken 5: the boot program is a small loader, the game
// proper is read to 0x001EA000 and called from there). There is no window and no segment to go by, so the run of non-empty 16 KiB units
// around the address is the image, as for a window, only longer: such a program is 1 to 2 MiB with data between its code.
bool loaded_run(std::uint32_t pc, std::uint32_t &base, std::uint32_t &size) {
    constexpr std::uint32_t kUnit = recomp::kWindowUnit, kLowest = 0x00100000u;
    if (pc < kLowest || pc >= kRamSize || (pc & 3u)) return false;
    const auto filled = [](std::uint32_t at) {
        for (std::uint32_t i = 0; i < kUnit; i += 8) {
            std::uint64_t word;
            std::memcpy(&word, g_ram + at + i, 8);
            if (word) return true;
        }
        return false;
    };
    std::uint32_t first = pc & ~(kUnit - 1), last = first;
    if (!filled(first)) return false;
    while (first > kLowest && last - first + kUnit < kLoadedCap / 2 && filled(first - kUnit)) first -= kUnit;
    while (last + 2 * kUnit <= kRamSize && last + kUnit - first < kLoadedCap && filled(last + kUnit)) last += kUnit;
    std::uint32_t begin = first, end = last + kUnit;
    // What the executable's own file fills (its code and its data, which the game writes all the time) is not part of the image.
    for (const auto &[address, bytes] : g->file_segments) {
        if (pc - address < bytes) return false;
        if (address >= end || address + bytes <= begin) continue;
        if (address > pc) end = std::min(end, address);
        else begin = std::max(begin, (address + bytes + 3u) & ~3u);
    }
    if (end - begin < 0x400u) return false;
    base = begin;
    size = end - begin;
    return true;
}

// Words of memory that point into the image [base, base + size) at something that is not zero: possible function starts. A jump table
// a data file brought in, a table of callbacks the game filled in at start-up, a function pointer in an object: none of them is in the
// image, so the search of the image does not see them, and each was one stop of its own (Tekken 5: 918 of 1350). Only those that nothing
// translated serves yet are of use.
std::vector<std::uint32_t> pointers_into(std::uint32_t base, std::uint32_t size) {
    std::vector<std::uint32_t> found;
    for (std::uint32_t at = 0; at + 4 <= kRamSize; at += 4) {
        std::uint32_t word;
        std::memcpy(&word, g_ram + at, 4);
        if (word - base < size && !(word & 3u)) found.push_back(word);
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    found.erase(std::remove_if(found.begin(), found.end(), [&](std::uint32_t target) {
        std::uint32_t word;
        std::memcpy(&word, g_ram + target, 4);
        return word == 0 || ps2::has_code(target);
    }), found.end());
    return found;
}

// Keeps of the pointers the ones that can be the start of a function: the instruction before it is the delay slot of a `jr ra` (zero
// padding between skipped), the way the code of a program is packed, or the `jr ra` itself when its delay slot is a nop. A pointer into the
// middle of a function (a jump table, a return address, a number that looks like an address) is no entry: for the program's own code the
// build has found its functions already (it looks at every word of the file), and what such a pointer would add is a copy of a function
// body from the middle on, with everything that body calls.
std::vector<std::uint32_t> function_starts(std::vector<std::uint32_t> pointers) {
    constexpr std::uint32_t kJrRa = 0x03E00008u;
    const auto word = [](std::uint32_t at) {
        std::uint32_t w;
        std::memcpy(&w, g_ram + at, 4);
        return w;
    };
    pointers.erase(std::remove_if(pointers.begin(), pointers.end(), [&](std::uint32_t target) {
        std::uint32_t at = target;
        for (int pad = 0; pad < 9; ++pad) {
            if (at < 8) return true;
            at -= 4;
            if (word(at)) return word(at) != kJrRa && word(at - 4) != kJrRa;
        }
        return true;
    }), pointers.end());
    return pointers;
}

// The image for code of the executable's segment [address, address + bytes) around `at`: all of the segment, or the longest stretch kLoadedCap
// allows around `at` when it is bigger than that. At least two units, so that a short segment still has room for a function's tail.
void segment_image(std::uint32_t address, std::uint32_t bytes, std::uint32_t at, std::uint32_t &base, std::uint32_t &size) {
    const std::uint32_t first = address & ~3u, last = first + (bytes & ~3u);
    base = first;
    if (last - first > kLoadedCap) base = std::max(first, std::min((at & ~3u) > kLoadedCap / 2 ? (at & ~3u) - kLoadedCap / 2 : first, last - kLoadedCap));
    size = std::min<std::uint32_t>(std::min(kLoadedCap, last - base), kRamSize - base);
    if (size < 2 * recomp::kWindowUnit) size = std::min<std::uint32_t>(2 * recomp::kWindowUnit, kRamSize - base);
}

// The targets of the calls and jumps (jal, j) of the image that point into the image and that something translated already serves
// (the build, a library made earlier, in place now). A translation of a miss in the program's own code leaves them alone: they stay
// calls through the dispatcher, and the library holds what is new, not the whole call tree below the one function that was missed.
std::vector<std::uint32_t> served_calls(const std::vector<std::uint8_t> &image, std::uint32_t base) {
    std::vector<std::uint32_t> targets;
    for (std::size_t at = 0; at + 4 <= image.size(); at += 4) {
        std::uint32_t word;
        std::memcpy(&word, image.data() + at, 4);
        if ((word >> 26) != 2u && (word >> 26) != 3u) continue;
        const std::uint32_t target = ((base + static_cast<std::uint32_t>(at) + 4u) & 0xF0000000u) | ((word & 0x03FFFFFFu) << 2);
        if (target - base < image.size()) targets.push_back(target);
    }
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    targets.erase(std::remove_if(targets.begin(), targets.end(), [](std::uint32_t t) { return !ps2::has_code(t); }), targets.end());
    return targets;
}

// A translation of the program's own segment: its code is the stretch the program's analysis reached, the rest of the segment is data
// (tables, strings, the game's variables), and a word of memory that points into the data is a number, not a function. What is served
// already is left alone (served_calls). The checks are the first words of the entries, as for any image with data between its code: a
// guess that was data and is rewritten takes only its own entry out.
void limit_to_new_code(recomp::LiveRequest &request) {
    ensure_analysis();
    if (g->program_analysis) {
        const auto [begin, end] = g->program_analysis->code_range();
        request.text_begin = begin;
        request.text_end = end;
    }
    request.sparse_checks = true;
    request.served = served_calls(request.image, request.base);
}

// Functions of the program itself that a translated image calls (jal, j) and nothing translated serves. The build never reached them,
// because only this code calls them (Tekken 5: the loader program's library, called by the game it loads: 47 stops of 0.2 to 1 s).
// They are translated right after the image, in one more library, instead of one stop each; their addresses go to entries.txt.
// Only the calls of the code that was translated count (LiveResult::calls_out): every word of the image that looks like a jal was taken
// before, and in the data of a loaded program (Final Fantasy X: 2 MiB of a spell's data around 4 KiB of code) those made 250 to 450
// "functions" of the program out of its data (0x00300000 up, every 0x40000: words like 0x0C0C0000), seconds of compiling while the game
// waited, and thousands of such addresses in entries.txt.
void translate_program_calls(const std::vector<std::uint32_t> &calls_out) {
    std::map<std::size_t, std::vector<std::uint32_t>> by_segment;
    for (const std::uint32_t target : calls_out) {
        for (std::size_t k = 0; k < g->segments.size(); ++k)
            if (target - g->segments[k].first < g->segments[k].second) {
                by_segment[k].push_back(target);
                break;
            }
    }
    for (auto &[k, targets] : by_segment) {
        std::sort(targets.begin(), targets.end());
        targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
        targets.erase(std::remove_if(targets.begin(), targets.end(), [](std::uint32_t t) { return ps2::has_code(t); }), targets.end());
        while (!targets.empty()) {
        std::uint32_t seg_base = 0, seg_size = 0;
        segment_image(g->segments[k].first, g->segments[k].second, targets.front(), seg_base, seg_size);
        std::vector<std::uint32_t> mine;
        for (const std::uint32_t t : targets)
            if (t - seg_base < seg_size) mine.push_back(t);
        if (mine.empty()) break;   // cannot happen: the first target is inside the image taken around it
        targets.erase(std::remove_if(targets.begin(), targets.end(), [&](std::uint32_t t) { return t - seg_base < seg_size; }), targets.end());
        recomp::LiveRequest request;
        request.base = seg_base;
        request.image.assign(g_ram + seg_base, g_ram + seg_base + seg_size);
        request.name = "main_" + recomp::window_name(request.base, request.image.data(), request.image.size());
        request.focused = true;
        request.entries = mine;
        request.candidates = function_starts(pointers_into(request.base, static_cast<std::uint32_t>(request.image.size())));
        limit_to_new_code(request);
        const auto began = Clock::now();
        const Built built = while_pumping([&] { return build_library(request, "functions of the program that " + std::to_string(mine.size()) + " calls reach", false, nullptr, nullptr); });
        std::size_t modules = 0;
        if (!built.ok || !load_library(built.library, modules, 1)) {
            if (!built.why.empty()) say("%s", built.why.c_str());
            continue;
        }
        say("switched in %zu functions of the program that the image calls: %.1f s (translate %.1f, compile %.1f, link %.1f), %zu instructions, %zu files", mine.size(), lb::seconds_since(began), built.timing.generate, built.timing.compile,
            built.timing.link, built.generated.code, built.files);
        remember(request.name, request.base, request.image, mine, true);
        }
    }
}

bool translate_missing(std::uint32_t pc) {
    if (!g || !g->ready || g->failed.count(pc)) return false;
    const auto began = Clock::now();
    std::error_code error;
    // The game waits from here on: builds that only improve code start no more compilers until it goes on.
    struct Waiting {
        Waiting() { ++g->priority_work; }
        ~Waiting() { --g->priority_work; }
    } waiting;

    // A window that settled earlier may have been built in the background by now: take it in, and the game goes on without a pause.
    if (g->done_count.load()) {
        take_finished();
        if (ps2::has_code(pc)) return true;
    }

    // Which window is it in: the same rule as scripts/windows.py capture (a window reaches as far as the game wrote to it).
    std::uint32_t base = 0, size = 0;
    bool found = false;
    for (const std::uint32_t b : g->windows) {
        const std::uint32_t extent = recomp::window_extent(g_ram, kRamSize, b);
        if (pc - b < extent && std::any_of(g_ram + b, g_ram + b + extent, [](std::uint8_t v) { return v != 0; })) {
            base = b;
            size = extent;
            found = true;
            break;
        }
    }
    // Not in a window: code of the program itself that its translation did not reach (a function of the program that only window code
    // calls, say; port.sh finds those by running the game and adds them to entries.txt). The program does not change, so two units
    // of memory around the address are the image.
    bool region = false;
    if (!found)
        for (const auto &[address, bytes] : g->segments)
            if (pc - address < bytes) {
                // The whole segment is the image: pointers found in memory (pointers_into) can name any function of it, and one stop then
                // translates all that the game has pointed at so far, not just the missed one.
                segment_image(address, bytes, pc, base, size);
                found = region = true;
                break;
            }
    bool flat = false;
    if (!found && loaded_run(pc, base, size)) found = flat = true;
    if (!found) {
        g->failed.insert(pc);
        // Say why loaded_run turned it down (a log of a tester is all that is known of such a stop: Tekken 5, issue 42) and which
        // translated modules know the address, whether in place or not.
        std::uint32_t words = 0;
        const std::uint32_t unit = pc & ~(recomp::kWindowUnit - 1);
        if (pc < kRamSize && unit + recomp::kWindowUnit <= kRamSize)
            for (std::uint32_t i = 0; i < recomp::kWindowUnit; i += 4) {
                std::uint32_t word;
                std::memcpy(&word, g_ram + unit + i, 4);
                words += word != 0;
            }
        say("no translated code at 0x%08X, and it is in none of the %zu code windows, not in the code of the program and not in memory the game loaded: the game stops (%u of %u words of memory in the 16 KiB at 0x%08X are not zero; %s)", pc,
            g->windows.size(), words, recomp::kWindowUnit / 4u, unit, ps2::module_report(pc).c_str());
        return false;
    }
    std::vector<std::uint8_t> image(g_ram + base, g_ram + base + size);
    const std::string name = (region ? "main_" : "") + recomp::window_name(base, image.data(), image.size());

    // The window settled a while ago and its translation is under way in the background: wait for the rest of it.
    if (!region && !flat && use_background(pc, base, name)) {
        say("switched in after %.1f s of waiting for the background translation", lb::seconds_since(began));
        return true;
    }
    if (flat && use_prefetch(pc)) return true;

    // A window image that was translated as a whole before (by this run or an earlier one) only lacks the entry point that was missed:
    // translating all of it again for that costs seconds. One that was not (the build has a module of the same code, made from the
    // entry points it knew) is looked through completely this time.
    const bool whole_done = g->whole.count(name) != 0 || (flat && g->flat_started.count(base) != 0);
    if (g->verbose) say("miss 0x%08X: %s", pc, ps2::module_report(pc).c_str());
    if (flat) dump_flat(pc, base, image, name);
    if (region) say("no translated code at 0x%08X (the program's own code, not reached by the build): translating it now, the game waits", pc);
    else say("no translated code at 0x%08X (%s 0x%08X, image %s, %u KiB): translating it now, the game waits", pc, flat ? "loaded code at" : "window", base, name.c_str(), size / 1024);

    recomp::LiveRequest request;
    request.base = base;
    request.image = image;
    request.name = name;
    static const bool force_focus = !ps2::os::env("PS2_EE_LIVE_FOCUS").empty();   // debugging: every miss translates only what it reaches
    request.focused = region || whole_done || force_focus;
    request.sparse_checks = flat;
    const auto pointers_began = Clock::now();
    if (region) limit_to_new_code(request);
    request.candidates = pointers_into(base, size);
    if (g->verbose && region) say("%zu pointers into the program's code, %zu of them follow a return", request.candidates.size(), function_starts(request.candidates).size());
    if (region) request.candidates = function_starts(std::move(request.candidates));
    const double pointers_s = lb::seconds_since(pointers_began);
    // The first translation of a whole window is the long one: it is compiled with little optimisation (the game waits for it), and the
    // same code is made again with the normal flags in the background afterwards. Single functions (the focused ones) are small: normal flags.
    const bool quick = !request.focused && g->two_step;
    request.entries.push_back(pc);
    std::size_t static_calls = 0, known_entries = 0;
    // An image that is translated as a whole now: the calls the program itself makes into the window, and what entries.txt knows of this
    // image from before, are translated together with the entry point that was missed, so that this is not repeated for each of them.
    const auto entries_began = Clock::now();
    if (!request.focused) add_window_entries(request, static_calls, known_entries);
    const double entries_s = lb::seconds_since(entries_began);

    const auto fail = [&](const char *why) {
        g->failed.insert(pc);
        if (++g->failures >= 2) {
            g->ready = false;
            say("translating failed twice: no more code is translated while playing (a log is in the work-* folder of %s)", ps2::os::utf8(g->cache).c_str());
        } else {
            say("%s", why);
        }
        return false;
    };

    const Built built = while_pumping([&] { return build_library(request, "0x" + lb::hex(pc, 8), false, nullptr, nullptr, quick); });
    if (!built.ok) {
        if (!built.why.empty()) say("%s", built.why.c_str());
        return fail("the game stops");
    }
    std::size_t modules = 0;
    const auto load_began = Clock::now();
    if (!load_library(built.library, modules, quick ? 0 : 1)) {
        say("the library made just now does not load (%s)", ps2::os::utf8(built.library.filename()).c_str());
        return fail("the game stops");
    }
    g->failures = 0;
    // A stop of more than a second always says where its time went (Final Fantasy X: 2.7 s for 9 instructions of the program's own
    // code, of which translate, compile and link were 0.3 s).
    if (g->verbose || lb::seconds_since(began) > 1.0)
        say("the stop in parts: what is served already and pointers in memory %.2f s, program analysis %.2f s, analysis of the window %.2f s, writing C++ %.2f s, compile %.2f s (processor time %.1f s, the longest compiler %.2f s, %zu files), link %.2f s, load %.2f s, the rest %.2f s",
            pointers_s, entries_s, built.generated.analyse_s, built.generated.codegen_s, built.timing.compile, built.timing.cpu, built.timing.longest, built.files, built.timing.link, lb::seconds_since(load_began),
            lb::seconds_since(began) - pointers_s - entries_s - built.timing.generate - built.timing.compile - built.timing.link - lb::seconds_since(load_began));
    say("switched in after %.1f s%s (translate %.1f, compile %.1f, link %.1f): %zu entry points%s%s, %zu pointers found in memory, %zu instructions, %zu files", lb::seconds_since(began), quick ? " (quick)" : "", built.timing.generate, built.timing.compile, built.timing.link,
        built.generated.accepted.size(), static_calls ? " (calls of the program included)" : "", known_entries ? " (entries.txt included)" : "", request.candidates.size(), built.generated.code, built.files);
    if (g->verbose) say("looking for pointers in memory took %.3f s", pointers_s);
    if (!region) translate_program_calls(built.generated.calls_out);
    if (flat) g->flat_started.insert(base);
    if (flat && built.generated.code_end > built.generated.code_begin) learn_flat_span(built.generated.code_begin, built.generated.code_end);
    if (!request.focused) {
        g->whole.insert(name);
        if (quick) g->fast.insert(name);
        write_marker(name, quick);
    }
    if (!flat) remember(name, base, image, {pc}, region);   // a loaded program is not an overlay of the build: eerecomp checks those word for word
    if (quick) queue_upgrade(base, name, std::move(image), flat, std::move(request.candidates), std::move(request.entries), std::move(built.generated.accepted));
    return true;
}

}  // namespace ps2::ee::live

#endif
