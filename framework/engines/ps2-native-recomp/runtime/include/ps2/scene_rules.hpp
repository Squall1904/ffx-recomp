#pragma once
// The scene skip's rules and decisions, without the machine (runtime/src/scene.cpp has the memory, the places in the program and the window's side):
// tests/scene_skip.cpp runs a made-up game through them.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ps2::scene {

// A function of the game's program that the rules count on: where it is (a second place for the programs in other languages, 0: none), how many words of it, and their sum (code_sum)
struct Code { std::uint32_t at[2] = {}, words = 0; std::uint64_t sum = 0; };

// The sum of a piece of the program (FNV-1a over its words). Where a call or a jump goes is left out: it moves from one language's program to the other, and the function stays the same.
inline std::uint64_t code_sum(const std::uint32_t *words, std::size_t count) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t w = words[i] >> 26 == 2 || words[i] >> 26 == 3 ? words[i] & 0xFC000000u : words[i];
        for (int b = 0; b < 32; b += 8) h = (h ^ (w >> b & 0xFFu)) * 0x100000001B3ull;
    }
    return h;
}

struct Test { std::uint32_t size = 4, address = 0, bits = 0xFFFFFFFFu; };

// The game's file (PS2_SCENE_FILE), one rule a line, numbers as in C, registers by name (another name is an error, and the file is not used):
//   tick <pc> <register> <address>   the place in the game's main loop that asks whether the world runs once more for this picture; the register counts the times so far, the s8 at the
//                                    address is how many it runs (1 in normal play)
//   line <pc> <register>             a script waits for a window that shows its whole text: is the button that closes it pressed (not 0)
//   page <pc> <pc> <register>        a window with more text than it holds asks whether the button that turns its page is pressed (not 0); two places, for programs in other languages
//   native <pc> <register>           a script calls the game's function with the number in that register
//   result <pc> <register> <register>    the end of such a call: the function's number, and the part of it that gives the result (0: it has none, and the result is 0)
//   voice <number> <number> <number> <pc>   the functions that get a spoken line ready and start it: left out, both, for a line met in a skip. The third one asks whether a voice plays: for a
//                                    line that was being spoken when the skip began, the part at the pc (the game's own: it stops the voice, and gives 0) is run in the place of its own, once
//   poll <pc> <register>             a script asks whether the function with that number, which it waits for, is done
//   time <number>...                 those of them that wait for time to pass or for a picture, not for steps of the world (a piece of music or a figure that is being loaded, a fade): while a
//                                    script waits for one, the world runs once for each picture, and the time passes with as little work as can be
//   unseen <pc> <register>           the game's main loop asks whether it is to draw something (or work something out that only the picture needs): not (0) while nothing is seen
//   seldom <pc> <register>           ... asks for something of that kind that keeps going on or that a script can ask about: no, but once in kSparse steps of the world
//   turn <pc>                        the game works the effects out once more: they have a loop of their own, after the one of the world, with as many turns as the world had steps
//   call <pc> <pc> <register> <function>    the game calls the function whose address is in the register (two places, for programs in other languages); the last one is a function that does nothing
//   sparse <function>[/<function>]... of those: what only the picture needs, called once in kSparse turns, and the one that does nothing in the others (after the /: where it is in the second program)
//   leave <pc> <pc> <register> <value>    a function that draws something asks at its beginning whether there is anything to draw: the value with which there is not (once in kSparse turns the game's own)
//   effect <number>...               the functions of the scripts that wait for an effect: while a script waits for one, nothing is sparse
//   event u8|u16|u32 <address> <bits>    an event is loaded while one of these bits is set
//   control u8|u16|u32 <address> <bits>  ... and the player has control
//   player u32 <address>             ... of the figure this holds (0: none)
//   windows <address> <count> <size>, window_state <offset> <low> <high> (u16, in use from low to high), window_choice <offset> <bits> (u8)
//   code <pc> <pc or 0> <words> <sum>   the program has this function there, in one of the two places; every place above has to lie in one of these. Another program is not touched
//   not u8|u16|u32 <address>         no skip while this is not 0
//   rest u8|u16|u32 <address> <value>    a skip ends when this gets another value (a menu was asked for, and opens after this picture)
//   stop <number>...                 functions of the scripts that end a skip before they run
//   stack <register> <values>        at the native place: the script's stack, a count (u32) and the values from that offset on; the last one is the function's last argument
//   shortcut <number> <value>...     ... but not that function called with one of these: a button that only does something more when it is pressed, nothing waits for it
//   brief <pc> <pc> <register>       the game asks the sound side to change a volume over so much time (two places, for programs in other languages): in a skip it takes 1, for nobody hears it. A
//                                    song that is loaded while the one before still fades away is never heard, and a skip leaves no time between the two
//   song <number> <address> <address> <address> <command> <address>    a script loads a song with that function: in a skip the one before, whose number (s32, below 0: none) is at the first address, is stopped at
//                                    once, by a command of 0x20 bytes (the command, the song) at the end of the list for the sound side: the list ends where the second address says, and
//                                    begins where the third does. The word at the last address is set with it: the function waits then until the list is sent, once a picture. A short piece, which the scripts leave to end by itself, would still go on and keep the memory that the next song needs
//   fade u16 <address>               how many pictures the fade of the screen still takes: one that is under way when the player gets control at the end of a skip ends behind the black
struct Rules {
    std::uint32_t tick_pc = 0, tick_reg = 0, count = 0;
    std::uint32_t line_pc = 0, line_reg = 0;
    std::uint32_t page_pc[2] = {}, page_reg = 0;
    std::uint32_t native_pc = 0, native_reg = 0;
    std::uint32_t poll_pc = 0, poll_reg = 0;
    std::vector<std::uint32_t> times, effects;   // in order
    std::vector<std::pair<std::uint32_t, std::uint32_t>> unseen, seldom;   // the place, the register
    std::uint32_t turn_pc = 0;
    std::uint32_t song_number = 0, song_now = 0, list_end = 0, list_begin = 0, song_stops = 0, list_waits = 0;
    struct Call { std::uint32_t pc[2] = {}, reg = 0, nothing = 0; };
    std::vector<Call> calls, leaves, briefs;   // (nothing: of the leaves, the value)
    std::vector<std::uint32_t> sparse[2];   // in order, in the first program and in the second
    int program = 0;                        // which of the two it is (stranger)
    std::uint32_t result_pc = 0, result_number = 0, result_part = 0, voice_ready = 0, voice_start = 0, voice_plays = 0, voice_stop = 0;
    Test event, control, player, fade;
    std::uint32_t windows = 0, window_count = 0, window_size = 0, state_at = 0, state_low = 0, state_high = 0, choice_at = 0, choice_bits = 0;
    std::vector<Code> code;
    std::vector<Test> nots, rests;   // (of the rests, the bits are the value)
    std::vector<std::uint32_t> stops;   // in order
    std::uint32_t stack_reg = 0, stack_values = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> shortcuts;
    std::string no_register;   // a name in the file that is not a register that can hold something: the rules are not used
    bool complete() const {
        if (!no_register.empty() || !tick_pc || !count || !line_pc || !native_pc) return false;
        if (!event.address || !control.address || !player.address || !windows || !window_size) return false;
        std::vector<std::uint32_t> places = {tick_pc, line_pc, native_pc};
        for (const std::uint32_t pc : {voice_stop, result_pc, poll_pc, turn_pc})   // (these need not be there)
            if (pc) places.push_back(pc);
        if (page_pc[0]) places.insert(places.end(), page_pc, page_pc + 2);
        for (const auto &u : unseen) places.push_back(u.first);
        for (const auto &u : seldom) places.push_back(u.first);
        for (const auto *list : {&calls, &leaves, &briefs})
            for (const Call &c : *list) places.insert(places.end(), c.pc, c.pc + 2);
        for (const Call &c : calls)
            if (!c.nothing) return false;
        return std::all_of(places.begin(), places.end(), [&](std::uint32_t pc) { return covered(pc); });
    }
    bool covered(std::uint32_t pc) const {
        return std::any_of(code.begin(), code.end(), [&](const Code &c) { return pc - c.at[0] < c.words * 4 || (c.at[1] && pc - c.at[1] < c.words * 4); });
    }
    // The first of the functions that this program does not have, or null: it is the program these rules are of. read(address, words): a piece of it (nothing: not in memory). A place that is given
    // twice is left with the one that is there.
    template <class Read> const Code *stranger(Read read) {
        for (const Code &c : code) {
            const auto here = [&](std::uint32_t at) { const std::uint32_t *w = at ? read(at, c.words) : nullptr; return w && code_sum(w, c.words) == c.sum; };
            const bool first = here(c.at[0]), second = !first && here(c.at[1]);
            if (!first && !second) return &c;
            const int gone = first ? 1 : 0;   // (each with its own: the two can overlap, 8 bytes apart)
            if (c.at[1]) program = first ? 0 : 1;
            if (c.at[1] && page_pc[gone] - c.at[gone] < c.words * 4) page_pc[gone] = 0;
        }
        return nullptr;
    }
    bool waits_for_time(std::uint32_t number) const { return std::binary_search(times.begin(), times.end(), number); }
    bool waits_for_effect(std::uint32_t number) const { return std::binary_search(effects.begin(), effects.end(), number); }
    bool is_sparse(std::uint32_t function) const { return std::binary_search(sparse[program].begin(), sparse[program].end(), function); }
    bool stops_at(std::uint32_t number) const { return std::binary_search(stops.begin(), stops.end(), number); }
    bool shortcut(std::uint32_t number, std::uint32_t value) const { return std::find(shortcuts.begin(), shortcuts.end(), std::pair{number, value}) != shortcuts.end(); }
};

inline Rules read_rules(std::istream &in) {
    static const char *const kRegs[32] = {"zero", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
                                          "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"};
    Rules r;
    const auto num = [](const std::string &t) { return static_cast<std::uint32_t>(std::strtoul(t.c_str(), nullptr, 0)); };
    const auto reg = [&r](const std::string &t) {
        for (std::uint32_t i = 1; i < 32; ++i)   // (not "zero": nothing can be read or answered there)
            if (t == kRegs[i]) return i;
        r.no_register = t;
        return 0u;
    };
    const auto test = [&](const std::vector<std::string> &w) {
        return Test{w[1] == "u8" ? 1u : w[1] == "u16" ? 2u : 4u, num(w[2]), w.size() > 3 ? num(w[3]) : 0xFFFFFFFFu};
    };
    for (std::string text; std::getline(in, text);) {
        std::istringstream fields(text.substr(0, text.find('#')));
        std::vector<std::string> w;
        for (std::string t; fields >> t;) w.push_back(t);
        if (w.size() < 2) continue;
        const std::string &k = w[0];
        if (k == "tick" && w.size() >= 4) r.tick_pc = num(w[1]), r.tick_reg = reg(w[2]), r.count = num(w[3]);
        else if (k == "line" && w.size() >= 3) r.line_pc = num(w[1]), r.line_reg = reg(w[2]);
        else if (k == "page" && w.size() >= 4) r.page_pc[0] = num(w[1]), r.page_pc[1] = num(w[2]), r.page_reg = reg(w[3]);
        else if (k == "native" && w.size() >= 3) r.native_pc = num(w[1]), r.native_reg = reg(w[2]);
        else if (k == "poll" && w.size() >= 3) r.poll_pc = num(w[1]), r.poll_reg = reg(w[2]);
        else if (k == "time") for (std::size_t i = 1; i < w.size(); ++i) r.times.push_back(num(w[i]));
        else if (k == "turn") r.turn_pc = num(w[1]);
        else if (k == "effect") for (std::size_t i = 1; i < w.size(); ++i) r.effects.push_back(num(w[i]));
        else if (k == "seldom" && w.size() >= 3) r.seldom.push_back({num(w[1]), reg(w[2])});
        else if (k == "call" && w.size() >= 5) r.calls.push_back({{num(w[1]), num(w[2])}, reg(w[3]), num(w[4])});
        else if (k == "leave" && w.size() >= 5) r.leaves.push_back({{num(w[1]), num(w[2])}, reg(w[3]), num(w[4])});
        else if (k == "sparse") for (std::size_t i = 1; i < w.size(); ++i) {
            const std::size_t cut = w[i].find('/');
            r.sparse[0].push_back(num(w[i].substr(0, cut))), r.sparse[1].push_back(num(cut == std::string::npos ? w[i] : w[i].substr(cut + 1)));
        }
        else if (k == "unseen" && w.size() >= 3) r.unseen.push_back({num(w[1]), reg(w[2])});
        else if (k == "result" && w.size() >= 4) r.result_pc = num(w[1]), r.result_number = reg(w[2]), r.result_part = reg(w[3]);
        else if (k == "voice" && w.size() >= 3) {
            r.voice_ready = num(w[1]), r.voice_start = num(w[2]);
            if (w.size() >= 5) r.voice_plays = num(w[3]), r.voice_stop = num(w[4]);
        }
        else if (k == "event" && w.size() >= 4) r.event = test(w);
        else if (k == "control" && w.size() >= 4) r.control = test(w);
        else if (k == "fade" && w.size() >= 3) r.fade = test(w);
        else if (k == "player" && w.size() >= 3) r.player = test(w);
        else if (k == "windows" && w.size() >= 4) r.windows = num(w[1]), r.window_count = num(w[2]), r.window_size = num(w[3]);
        else if (k == "window_state" && w.size() >= 4) r.state_at = num(w[1]), r.state_low = num(w[2]), r.state_high = num(w[3]);
        else if (k == "window_choice" && w.size() >= 3) r.choice_at = num(w[1]), r.choice_bits = num(w[2]);
        else if (k == "not" && w.size() >= 3) r.nots.push_back(test(w));
        else if (k == "rest" && w.size() >= 4) r.rests.push_back(test(w));
        else if (k == "stack" && w.size() >= 3) r.stack_reg = reg(w[1]), r.stack_values = num(w[2]);
        else if (k == "shortcut") for (std::size_t i = 2; i < w.size(); ++i) r.shortcuts.push_back({num(w[1]), num(w[i])});
        else if (k == "song" && w.size() >= 7) r.song_number = num(w[1]), r.song_now = num(w[2]), r.list_end = num(w[3]), r.list_begin = num(w[4]), r.song_stops = num(w[5]), r.list_waits = num(w[6]);
        else if (k == "brief" && w.size() >= 4) r.briefs.push_back({{num(w[1]), num(w[2])}, reg(w[3])});
        else if (k == "code" && w.size() >= 5) r.code.push_back({{num(w[1]), num(w[2])}, num(w[3]), std::strtoull(w[4].c_str(), nullptr, 16)});
        else if (k == "stop") for (std::size_t i = 1; i < w.size(); ++i) r.stops.push_back(num(w[i]));
    }
    std::sort(r.stops.begin(), r.stops.end()), std::sort(r.times.begin(), r.times.end()), std::sort(r.effects.begin(), r.effects.end());
    for (auto &s : r.sparse) std::sort(s.begin(), s.end());
    return r;
}

// What the game is doing, looked at once each time the world runs
struct Look {
    bool event = false;     // an event is loaded (not between two maps)
    bool control = false;   // the player moves a figure
    bool barred = false;    // a battle, the game's menu
    bool line = false;      // a window with a line is up
    bool choice = false;    // ... with a choice
    bool asked = false;     // the game was asked for a menu (by the player's Triangle too: in a scene it says no then)
};

// When a scene can be skipped, when a skip ends, how often the world runs for each picture, and what is answered where the game waits for the player to have read a window
class Skip {
public:
    static constexpr std::uint32_t kInputTicks = 50;     // 2 s of the game: a place whose scripts asked for the pad this short a time ago is not a scene
    static constexpr std::uint32_t kControlTicks = 20;   // the player has had control this long: the scene is over (some scenes give it for a moment between two maps)
    static constexpr std::uint32_t kMost = 25 * 60 * 40; // 40 min of the game at most
    static constexpr std::uint32_t kQuiet = 25 * 60 * 5; // 5 min of the game without a line, a window or another map: nothing goes on that a skip could end

    static constexpr std::uint32_t kLongWait = 100;      // 4 s of the game: a wait for time (Rules::times) is over sooner as a rule (music is loaded in 3 s)
    static constexpr std::uint32_t kOwn = 40, kLoop = 1500;   // pictures without the main loop: the game is in a loop of its own, a menu or a pause, and waits for the player there; or refreshes (30 s)
    static constexpr std::uint32_t kOwedMost = 1000;     // refreshes (20 s) of the sound side's time that are made up for at once: longer than the effects of a scene last
    static constexpr std::uint32_t kFade = 600, kFadeMore = 60;   // refreshes a fade is waited for at most, and what the sound side needs after it
    static constexpr std::uint32_t kPause = 4;           // pictures without the main loop: not a map that is being loaded
    static constexpr std::uint32_t kStale = 25;          // ... and this many: what was seen of the scene is old, and nothing can be skipped
    static constexpr std::uint32_t kSparse = 16;         // steps of the world, or turns of the effects

    bool on() const { return on_; }
    const char *ended() const { return ended_; }

    // a scene goes on and can be skipped
    bool can() const { return look_.event && !look_.control && !look_.barred && !look_.choice && ticks_ >= input_until_ && idle_ < kStale; }

    // no skip comes of a wish any more: the player has control or something to do, or the game shows pictures of a loop of its own (the pause; while it loads a map it shows none)
    bool over() const { return look_.control || look_.barred || look_.choice || ticks_ < input_until_ || own_ >= kPause; }
    // the last skip ended because the scene did, and the player has control
    bool finished() const { return !on_ && finished_; }

    void start() {
        if (on_ || !can()) return;
        on_ = true, finished_ = false, owed_ = 0, held_ = 0, ran_ = 0, quiet_ = 0, waits_ = waited_ = effect_ = effects_ = false, wait_ = 0, ended_ = "";
    }
    void stop(const char *why) {
        if (on_) ended_ = why;
        on_ = false;
    }

    // Each refresh of the screen, whatever the game does: a skip can end without its main loop
    // (turned: to another picture. The game loads a map without the main loop too, but shows nothing new there)
    void refresh(bool turned) {
        if (idle_ < kLoop) ++idle_;
        own_ += turned;
        if (fades_) --fades_;
        if (idle_ >= kLoop || own_ >= kOwn) stop("the game does something else");
    }
    // The pictures are wanted all the same, for a while (a quick save takes one)
    void draw(bool on) { draw_ = on; }

    // At the top of the game's loop: the world has run `done` times for this picture; how many times it is to run. `most`: the times for a picture in a skip.
    std::uint32_t tick(std::uint32_t done, const Look &now, std::uint32_t most) {
        const Look before = look_;
        idle_ = own_ = 0;
        look_ = now;
        if (done) ++ticks_, waits_ = waited_, waited_ = false, wait_ = waits_ ? wait_ + 1 : 0, effects_ = effect_, effect_ = false;
        if (on_ && done) {
            ++ran_;
            if (done > 1) owed_ = std::min(owed_ + 2, kOwedMost);   // (a step is two refreshes long)
            held_ = now.control ? held_ + 1 : 0;
            quiet_ = now.event && now.line == before.line ? quiet_ + 1 : 0;   // (a window that comes or goes)
            if (now.barred) stop("a battle or the menu");
            else if (now.choice) stop("a choice");
            else if (now.asked && !before.asked) stop("a menu opens");
            else if (held_ >= kControlTicks) stop("the player has control"), finished_ = true;
            else if (quiet_ >= kQuiet) stop("nothing goes on");
            else if (ran_ >= kMost) stop("too long");
        }
        if (!done) ++pictures_;
        if (!done) return 1;                                                    // (every picture has one at least; also puts a count left by a saved state right)
        return fast() && !waits_ && !fades_ && done < most ? done + 1 : done;                         // the count ends as the times the world ran: the loop that draws the effects reads it too
    }
    // A script waits for time (Rules::times), asked again at each step: more steps would not bring it on
    void time() { waited_ = true; }
    // A volume changes over so many refreshes (Rules::briefs): is it to take no time? One that has begun before the skip has to be over first: until then the world runs once a picture.
    bool brief(std::uint32_t refreshes) {
        if (!on_) fades_ = std::max(fades_, std::min(refreshes, kFade) + kFadeMore);
        return on_;
    }
    // How long (refreshes) the scene has gone on since the last time this was asked and the sound side has not: it is given that time before a script loads a song, and at the end of the skip. An effect of the
    // scene would else sound on after it for up to its whole length.
    std::uint32_t owed() { return std::exchange(owed_, 0); }
    // ... or for an effect (Rules::effects)
    void effect() { effect_ = true; }
    // Nothing is drawn, for nobody sees it. (In an unusually long wait it is now and then: it may be the drawing that the script waits for.)
    bool blind() const { return on_ && !draw_ && (wait_ < kLongWait || pictures_ % 8 != 0); }
    // The effects are worked out once more: is what only the picture needs left out this time?
    void turn() { ++turns_; }
    bool sparse() const { return blind() && !effects_ && turns_ % kSparse != 0; }
    std::uint32_t steps() const { return ran_; }   // of the world, in this skip
    // the world runs at full speed: not while the player has control for the moment
    bool fast() const { return on_ && !look_.control; }
    // the line that is up counts as read
    bool confirms(const Look &now) const { return on_ && now.event && !now.control && !now.barred && now.line && !now.choice; }
    // A spoken line gets ready (or is started): is it left out? What was so when it got ready holds for its start too.
    bool silent(bool ready) {
        if (ready) silent_ = on_, quiet_ = 0;
        else spoken_ = !silent_;
        return silent_;
    }
    // A script asks whether a voice plays: is it to be stopped, one that began before the skip? Once for each.
    bool hush() {
        if (!on_ || !spoken_) return false;
        spoken_ = false;
        return true;
    }
    // a script calls a function that waits for the player: the skip is over before it runs
    void input() {
        input_until_ = ticks_ + kInputTicks;
        stop("the scene asks for the player");
    }

private:
    Look look_;
    bool on_ = false, silent_ = false, spoken_ = false, waits_ = false, waited_ = false, effect_ = false, effects_ = false, draw_ = false, finished_ = false;
    const char *ended_ = "";
    std::uint64_t ticks_ = 0, input_until_ = 0;
    std::uint32_t held_ = 0, ran_ = 0, quiet_ = 0, wait_ = 0, pictures_ = 0, turns_ = 0, idle_ = 0, fades_ = 0, own_ = 0, owed_ = 0;
};

// The count of the main loop is written in a skip only, and once more after it: a patch or a cheat may use it too
class Count {
public:
    // At the top of the loop: what to write there, or -1. skipping: before or after Skip::tick, which gave n; is: what is there.
    int write(bool skipping, std::uint32_t done, std::uint32_t n, std::uint8_t is) {
        if (skipping) {
            if (!ours_) ours_ = true, own_ = done ? 1 : is;
            return static_cast<int>(n);
        }
        if (!ours_) return -1;
        if (done) return static_cast<int>(n);   // (the skip ended in the middle of the count)
        ours_ = false;
        return own_;
    }
    void loaded() { ours_ = true, own_ = 1; }   // (a state saved in a skip has the skip's count in it)

private:
    bool ours_ = false;
    std::uint8_t own_ = 1;
};

// When the screen can be seen again after a skip: once the game shows a picture that was drawn whole since then. The first ones it turns to were begun in the skip, with nothing in them, or are the
// last of the scene before.
class Veil {
public:
    static constexpr int kPictures = 3;
    static constexpr std::uint32_t kMost = 100;   // refreshes (2 s): a place that shows one and the same picture all the time
    bool down() const { return down_; }
    // each refresh; shown: where in the memory the picture on the screen is
    void refresh(bool skipping, std::uint64_t shown) {
        if (skipping) down_ = true, again();
        else if (down_ && (turned(shown) || ++waited_ >= kMost)) down_ = false;
        last_ = shown;
    }
    void again() { turns_ = 0, waited_ = 0; }   // count from now on
    // the same count without the black (a picture that is wanted in the middle of a skip): is it there?
    bool glance(std::uint64_t shown) {
        const bool there = turned(shown);
        last_ = shown;
        return there;
    }

private:
    bool turned(std::uint64_t shown) { return (turns_ += shown != last_) >= kPictures; }
    bool down_ = false;
    int turns_ = 0;
    std::uint32_t waited_ = 0;
    std::uint64_t last_ = 0;
};

// When the game gets nothing of what the player presses: from the wish to skip on until the black is over. Each reason has an end of its own, so that no button is ever kept back for good: the wish
// counts for a moment only, the skip and the black after it have their limits (Skip, Veil), and the window's black counts only for a while after them. The wish itself stays longer: where a map is
// being loaded inside a scene, the skip begins when it is there. It is dropped where no skip can come of it (Skip::over: the game's pause has just opened, or the scene has ended).
class Hold {
public:
    static constexpr std::uint32_t kWish = 250;    // refreshes (5 s): a map is loaded sooner
    static constexpr std::uint32_t kHeld = 10;     // where a scene goes on, the main loop comes round every two to four
    static constexpr std::uint32_t kBlack = 150;   // the window needs some 20 to show the first new picture
    void wish() { wish_ = kWish; }
    void forget() { wish_ = 0; }
    bool wished() const { return wish_ != 0; }
    // each refresh. over: Skip::over; hidden: it is being skipped, or the game has no new picture up yet; black: the window still shows none
    void refresh(bool over, bool hidden, bool black) {
        if (wish_) wish_ = over ? 0 : wish_ - 1;
        late_ = black && !hidden ? std::min(late_ + 1, kBlack) : 0;
        on_ = wish_ > kWish - kHeld || hidden || (black && late_ < kBlack);
    }
    bool on() const { return on_; }

private:
    std::uint32_t wish_ = 0, late_ = 0;
    bool on_ = false;
};

// The player's hands while the screen is black: the game gets no button and no stick. One that is held is no new press afterwards: it counts again once it was let go.
class Hands {
public:
    // each refresh, for each port; true: the sticks are at rest too, whatever they say. buttons: what is pressed, and what the game gets of it
    bool take(bool black, std::uint16_t &buttons) {
        held_ = black ? buttons : static_cast<std::uint16_t>(held_ & buttons);
        buttons = static_cast<std::uint16_t>(buttons & ~held_);
        return black;
    }
    bool any() const { return held_ != 0; }

private:
    std::uint16_t held_ = 0;
};

}
