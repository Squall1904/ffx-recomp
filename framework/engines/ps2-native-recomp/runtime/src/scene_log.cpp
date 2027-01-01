#include "scene_log.hpp"

#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace ps2::scene::tests {
namespace {

std::vector<std::uint32_t> numbers(const std::string &list) {
    std::vector<std::uint32_t> v;
    std::istringstream in(list);
    for (std::string t; std::getline(in, t, ',');) v.push_back(static_cast<std::uint32_t>(std::strtoul(t.c_str(), nullptr, 0)));
    return v;
}

std::uint64_t g_over_at = ~0ull;   // the frame of that end
const char *g_over = "";

}

// PS2_SCENE_LOG=<file> (tests): what a scene leaves behind, to compare one that was watched with one that was skipped: a record each time the event changes, the
// player gets or loses control (for good: kControlTicks), a battle or the menu begins or ends, or a script asks for the player another way than before (asks: the function's number). PS2_SCENE_LOG_MEMORY=<address>,<bytes>[;...]: the memory each record
// holds (@<address>+<offset>,<bytes>: from that far behind the address kept there).
// PS2_SCENE_LOG_END=<frame>: the run ends at the first record after that frame with the player in control, or in a battle or the menu, or when a script calls
// one of the functions of PS2_SCENE_LOG_END_AT=<number>,... PS2_SCENE_LOG_AFTER=<frames>: it goes on for so many, and nothing is skipped any more.
void record(const Look &now, bool skipping, std::uint32_t asks) {
    static const std::string path = os::env("PS2_SCENE_LOG");
    if (path.empty()) return;
    struct Area { std::uint32_t address = 0, offset = 0, bytes = 0; bool kept = false; };
    static const std::vector<Area> areas = [] {
        std::vector<Area> v;
        std::istringstream in(os::env("PS2_SCENE_LOG_MEMORY"));
        for (std::string t; std::getline(in, t, ';');) {
            const auto num = [](const char *at, char **end) { return static_cast<std::uint32_t>(std::strtoul(at, end, 0)); };
            Area a;
            a.kept = !t.empty() && t[0] == '@';
            char *end = nullptr;
            a.address = num(t.c_str() + (a.kept ? 1 : 0), &end);
            if (*end == '+') a.offset = num(end + 1, &end);
            if (*end == ',') a.bytes = num(end + 1, &end);
            if (a.bytes && a.bytes <= 0x100000) v.push_back(a);
        }
        return v;
    }();
    static int last = -1, steady = 0, written = -1;
    static std::uint32_t map = ~0u;
    static std::uint32_t asked = 0;
    static const std::uint64_t end = [] { const std::string v = os::env("PS2_SCENE_LOG_END"); return v.empty() ? ~0ull : std::strtoull(v.c_str(), nullptr, 10); }();
    static bool from_end = false;
    if (!from_end && frame_count() > end) from_end = true, written = -1;   // (the end counts also where nothing changed since: a short scene in the room the run began in)
    const int plain = (now.event ? 1 : 0) | (now.control ? 2 : 0) | (now.barred ? 4 : 0), state = asks ? static_cast<int>(asks << 4) | plain : plain;
    const std::uint32_t here = areas.empty() ? 0 : get(areas[0].address, 2);
    if (asks) {
        if (here == map && asks == asked) return;
        asked = asks;
    } else {
        steady = state == last ? steady + 1 : 0;
        last = state;
        if (here == map && (state == written || steady < static_cast<int>(Skip::kControlTicks))) return;
        map = here, written = state;
    }
    static std::FILE *f = os::open(path, "wb");
    if (!f) return;
    const std::uint32_t head[4] = {0x4E454353u, static_cast<std::uint32_t>(frame_count()), static_cast<std::uint32_t>(state), skipping ? 1u : 0u};
    std::fwrite(head, 4, 4, f);
    for (const Area &a : areas) {
        std::vector<std::uint8_t> bytes(a.bytes);
        const std::uint32_t from = (a.kept ? get(a.address, 4) & 0x1FFFFFFFu : a.address) + a.offset;
        if ((!a.kept || get(a.address, 4)) && from < kRamSize && a.bytes <= kRamSize - from) std::memcpy(bytes.data(), g_ram + from, a.bytes);
        std::fwrite(bytes.data(), 1, a.bytes, f);
    }
    std::fflush(f);
    static const std::uint64_t after = std::strtoull(os::env("PS2_SCENE_LOG_AFTER").c_str(), nullptr, 10);
    const auto over = [](const char *why) {
        if (!after) return halt(why);
        if (g_over_at != ~0ull) return;
        g_over_at = frame_count(), g_over = why;
        std::fprintf(stderr, "[scene] over at frame %llu, the run goes on for %llu\n", static_cast<unsigned long long>(g_over_at), static_cast<unsigned long long>(after));
    };
    static const std::vector<std::uint32_t> ends = numbers(os::env("PS2_SCENE_LOG_END_AT"));
    if (frame_count() > end && std::find(ends.begin(), ends.end(), asks) != ends.end()) over("the scene is over: it asks for the player");
    if (frame_count() > end && !asks && (state & 6)) over(state & 4 ? "the scene is over: a battle or the menu" : "the scene is over: the player has control");
}

// PS2_SCENE_CALLS=<number>,...: what the scripts call of these is written to the log, with its arguments
void call(std::uint32_t number, std::uint32_t stack, std::uint32_t values, std::uint32_t step) {
    static const std::vector<std::uint32_t> wanted = numbers(os::env("PS2_SCENE_CALLS"));
    if (std::find(wanted.begin(), wanted.end(), number) == wanted.end()) return;
    const std::uint32_t all = get(stack, 4), count = std::min(all, 6u);
    std::string text;
    for (std::uint32_t i = 0; i < count; ++i) text += " " + std::to_string(static_cast<std::int32_t>(get(stack + values + 4 * (all - count + i), 4)));
    std::fprintf(stderr, "[scene] frame %llu step %u call %04X:%s\n", static_cast<unsigned long long>(frame_count()), step, number, text.c_str());
}

// PS2_SCENE_SKIP_AT=<frame>: the skip asked for at that frame, and at once at every scene after it
bool asks(bool possible) {
    static const std::uint64_t from = [] { const std::string v = os::env("PS2_SCENE_SKIP_AT"); return v.empty() ? ~0ull : std::strtoull(v.c_str(), nullptr, 10); }();
    static const std::uint64_t after = std::strtoull(os::env("PS2_SCENE_LOG_AFTER").c_str(), nullptr, 10);
    if (g_over_at != ~0ull && frame_count() >= g_over_at + after) halt(g_over);
    return possible && frame_count() >= from && g_over_at == ~0ull;
}

}
