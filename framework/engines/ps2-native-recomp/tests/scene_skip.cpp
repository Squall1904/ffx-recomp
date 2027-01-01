// The scene skip's rules file and decisions (runtime/include/ps2/scene_rules.hpp) with a made-up game: no game and no runtime needed. The game here has the shape of Final Fantasy X's main
// loop: for each picture it runs the world as often as a count says, reading the count again each time, and a scene is a script of waits, lines, a choice and a place that reads the pad.
#include "ps2/scene_rules.hpp"

#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace {
int g_bad = 0;
void check(bool ok, const char *what) {
    if (!ok) ++g_bad;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

// a made-up program: six words, the second of them a call
const std::uint32_t kProgram[6] = {0x27BDFFF0, 0x0C000123, 0x24020001, 0x03E00008, 0x8C620010, 0x03E00008};
std::string sum(const std::uint32_t *words, std::size_t count) {
    char text[24];
    std::snprintf(text, sizeof text, "%016llX", static_cast<unsigned long long>(ps2::scene::code_sum(words, count)));
    return text;
}

using ps2::scene::Look;
using ps2::scene::Skip;

// One entry of the scene's script: w wait n steps, l a line (until the confirm button), v a spoken line that lasts n steps by itself, c a choice in a window (until the player answers), q one in a function,
// p the pad is read (until the player presses), g control given, t control taken, b a battle, f the flag n is set
struct Step { char what; int n; };

struct Game {
    std::vector<Step> script;
    std::size_t at = 0;
    int left = -1;
    Look look{true, false, false, false, false};
    std::vector<int> flags;
    std::uint64_t steps = 0, pictures = 0;
    int answered = 0, by_player = 0;   // choices answered; how many times the player pressed
    bool player_presses = false;

    void world(Skip &skip) {   // the world runs once: at most one entry of the script ends
        ++steps;
        if (at >= script.size()) return;
        const Step &s = script[at];
        const bool confirm = skip.confirms(look) || player_presses;
        const auto next = [&] { ++at, left = -1, look.line = look.choice = false; };
        switch (s.what) {
        case 'w': if (left < 0) left = s.n; if (--left <= 0) next(); break;
        case 'v': if (left < 0) left = s.n, look.line = true; else if (--left <= 0 || confirm) next(); break;
        case 'l': if (!look.line) look.line = true; else if (confirm) next(); break;
        case 'c': look.line = look.choice = true; if (player_presses) ++answered, next(); break;   // (seen by its window alone)
        case 'q': skip.input(); if (player_presses) ++answered, next(); break;                      // a choice that is known by the function it calls
        case 'p': skip.input(); if (player_presses) next(); break;
        case 'g': look.control = true; next(); break;
        case 't': look.control = false; next(); break;
        case 'b': look.barred = true; break;
        case 'f': flags.push_back(s.n); next(); break;
        }
    }
    void picture(Skip &skip, std::uint32_t most) {
        ++pictures;
        for (std::uint32_t done = 0; done < skip.tick(done, look, most); ++done) world(skip);
    }
};

const std::vector<Step> kScene = {{'w', 100}, {'v', 80}, {'f', 1}, {'v', 60}, {'l', 0}, {'f', 2}, {'w', 200}, {'g', 0}, {'w', 3}, {'t', 0}, {'w', 50}, {'f', 3}, {'g', 0}, {'w', 1000}};
}

int main() {
    {
        std::istringstream in("# a note\ntick 0x100 s2 0x2000\nline 0x104 v0\npage 0x110 0x114 v0\nnative 0x108 a0\npoll 0x100 a1\ntime 0x105 0x400D\neffect 0x8004\nunseen 0x10C v1\nunseen 0x100 v0\nseldom 0x104 v0\nturn 0x108\ncall 0x110 0x114 s7 0x900\nsparse 0x700/0x704 0x600/0x604\nleave 0x110 0x114 v0 0xFFFF\nbrief 0x110 0x114 a1\nsong 0x102 0x2600 0x2604 0x2608 0x24 0x260C\nresult 0x10C s2 v0\nvoice 0xD5 0xD6 0xD8 0x100\nevent u32 0x2200 1\ncontrol u32 0x2200 2\n"
                              "player u32 0x2300\nfade u16 0x2610\nwindows 0x2400 8 0x2C\nwindow_state 0x14 1 2\nwindow_choice 0x1D 0x20\nnot u8 0x2500   # a battle\nrest u32 0x2504 0xFFFFFFFF\nstack a3 4\nshortcut 0x4D 7 8\nstop 0x7D 0x44 0x4D\n"
                              "code 0x100 0 3 " + sum(kProgram, 3) + "\ncode 0x10C 0 1 " + sum(kProgram + 3, 1) + "\ncode 0x110 0x114 2 " + sum(kProgram + 4, 2) + "\n");
        const ps2::scene::Rules r = ps2::scene::read_rules(in);
        check(r.complete(), "the rules are read whole");
        check(r.tick_reg == 18 && r.native_reg == 4 && r.result_part == 2 && r.stack_reg == 7, "registers by name");
        check(r.page_pc[0] == 0x110 && r.page_pc[1] == 0x114 && r.page_reg == 2 && r.line_pc == 0x104 && r.voice_stop == 0x100, "a place for each program");
        check(r.stops_at(0x44) && r.stops_at(0x7D) && !r.stops_at(0x46), "the functions that end a skip");
        check(r.shortcut(0x4D, 8) && !r.shortcut(0x4D, 5) && !r.shortcut(0x4C, 8), "a button that is only a shortcut");
        check(r.poll_pc == 0x100 && r.poll_reg == 5 && r.waits_for_time(0x400D) && !r.waits_for_time(0x8004) && r.waits_for_effect(0x8004) && !r.waits_for_effect(0x105), "the functions a script waits for");
        check(r.unseen.size() == 2 && r.unseen[1].first == 0x100 && r.unseen[1].second == 2 && r.seldom.size() == 1 && r.calls.size() == 1 && r.turn_pc == 0x108 && r.calls[0].reg == 23 && r.calls[0].nothing == 0x900 && r.leaves.size() == 1 && r.leaves[0].pc[1] == 0x114 && r.leaves[0].reg == 2 && r.leaves[0].nothing == 0xFFFF, "the drawing that nobody sees");
        check(r.is_sparse(0x600) && r.is_sparse(0x700) && !r.is_sparse(0x604), "what is seldom called");
        check(r.nots.size() == 1 && r.nots[0].size == 1 && r.control.bits == 2, "sizes and bits");
        check(r.rests.size() == 1 && r.rests[0].address == 0x2504 && r.rests[0].bits == 0xFFFFFFFFu, "a place that holds one value at rest");
        check(r.song_number == 0x102 && r.song_now == 0x2600 && r.list_end == 0x2604 && r.list_begin == 0x2608 && r.song_stops == 0x24 && r.list_waits == 0x260C, "how a song makes room for the next");
        check(r.fade.size == 2 && r.fade.address == 0x2610, "the screen's fade");
        // the program in memory from 0x100 on, as the rules know it; the function with two places at the first of them, or 4 bytes on (the two overlap)
        std::vector<std::uint32_t> memory(kProgram, kProgram + 6);
        const auto read = [&](std::uint32_t at, std::uint32_t words) { return at >= 0x100 && at + words * 4 <= 0x100 + memory.size() * 4 ? &memory[(at - 0x100) / 4] : nullptr; };
        ps2::scene::Rules here = r, on = r, call = r, other = r, moved = r;
        check(!here.stranger(read) && here.page_pc[0] == 0x110 && !here.page_pc[1], "the program the rules know, with its own one of two places");
        memory.insert(memory.begin() + 4, 1, 0u);
        check(!on.stranger(read) && !on.page_pc[0] && on.page_pc[1] == 0x114, "the same program in another language, its places close to the others");
        check(!here.program && on.program == 1 && on.is_sparse(0x604) && !on.is_sparse(0x600), "each with the functions where they are in it");
        memory[1] = 0x0C000777;
        check(!call.stranger(read), "a call that goes somewhere else is the same function");
        memory[2] ^= 0x10000;
        check(other.stranger(read) == &other.code[0], "one other instruction: another program");
        memory.assign(6, 0u);
        check(moved.stranger(read), "nothing there: another program");
        std::istringstream part("tick 0x100 s2 0x2000\n");
        check(!ps2::scene::read_rules(part).complete(), "a part of the rules is not enough");
        for (const char *const bad : {"s9", "zero", "0x2000"}) {
            std::istringstream again(in.str().replace(in.str().find("line 0x104 v0"), 13, std::string("line 0x104 ") + bad));
            const ps2::scene::Rules wrong = ps2::scene::read_rules(again);
            check(!wrong.complete() && wrong.no_register == bad, (std::string("\"") + bad + "\" for a register: the rules are not used").c_str());
        }
        ps2::scene::Rules loose = r;
        loose.code.pop_back();
        check(!loose.complete(), "nor a place in no function that is checked");
        std::uint32_t ps2::scene::Rules::*const places[] = {&ps2::scene::Rules::tick_pc, &ps2::scene::Rules::line_pc, &ps2::scene::Rules::native_pc, &ps2::scene::Rules::result_pc, &ps2::scene::Rules::voice_stop,
                                                           &ps2::scene::Rules::poll_pc, &ps2::scene::Rules::turn_pc};
        int let_through = 0;
        for (const auto place : places) {
            ps2::scene::Rules one = r;
            one.*place = 0x400;
            let_through += one.complete();
        }
        for (const int which : {0, 1}) {
            ps2::scene::Rules page = r, leave = r, brief = r;
            page.page_pc[which] = 0x400, leave.leaves[0].pc[which] = 0x400, brief.briefs[0].pc[which] = 0x400;
            let_through += page.complete() + leave.complete() + brief.complete();
        }
        check(!let_through, "whichever place it is");
        ps2::scene::Rules far = r, away = r, rare = r, called = r;
        far.unseen[0].first = 0x400, away.poll_pc = 0x400, rare.seldom[0].first = 0x400, called.calls[0].pc[1] = 0x400;
        check(!far.complete() && !away.complete() && !rare.complete() && !called.complete(), "also of the drawing and of a script's waits");
    }
    Game watched, skipped;
    watched.script = skipped.script = kScene;
    {   // watched: one step a picture, the player presses at the line that waits
        Skip skip;
        while (watched.at < kScene.size() - 1 && watched.pictures < 5000) {
            watched.player_presses = watched.script[watched.at].what == 'l';
            watched.picture(skip, 8);
        }
        check(watched.steps == watched.pictures, "without a skip the world runs once a picture");
        check(!skip.can(), "nothing to skip with the player in control");
    }
    {
        Skip skip;
        skipped.picture(skip, 8);
        check(skip.can(), "a scene can be skipped");
        skip.start();
        while (skip.on() && skipped.pictures < 5000) skipped.picture(skip, 8);
        check(skipped.flags == watched.flags && skipped.flags.size() == 3, "a skipped scene sets the same flags in the same order");
        check(skip.finished(), "its end is the scene's");
        check(std::string(skip.ended()) == "the player has control", "it ends when the player has control for good, not for a moment on the way");
        check(skipped.pictures * 4 < watched.pictures, "in far fewer pictures");
        check(skipped.steps <= watched.steps + Skip::kControlTicks, "and no more steps of the world");
        const std::uint64_t steps = skipped.steps, pictures = skipped.pictures;
        for (int i = 0; i < 10; ++i) skipped.picture(skip, 8);
        check(skipped.steps - steps == 10 && skipped.pictures - pictures == 10, "after it once a picture again");
    }
    for (const char what : {'c', 'q', 'p', 'b'}) {
        Game g;
        g.script = {{'w', 20}, {'f', 1}, {what, 0}, {'f', 2}};
        Skip skip;
        g.picture(skip, 8);
        skip.start();
        for (int i = 0; i < 200; ++i) g.picture(skip, 8);
        const std::string name = what == 'c' ? "a choice in a window" : what == 'q' ? "a choice in a function" : what == 'p' ? "a place that reads the pad" : "a battle";
        check(!skip.on() && g.flags.size() == 1 && !g.answered, (name + " ends the skip and is left to the player").c_str());
        skip.start();
        check(!skip.on() && !skip.can(), (name + " cannot be skipped").c_str());
    }
    {   // the control comes in the middle of a picture's steps: not one step more at the fast pace
        Game g;
        g.script = {{'w', 11}, {'g', 0}, {'w', 1000}};
        Skip skip;
        g.picture(skip, 8);
        skip.start();
        while (!g.look.control) g.picture(skip, 8);
        check(g.steps == 12, "the picture ends with the step that gave the control");
        check(!skip.confirms(g.look), "nothing counts as read for a player who has control");
    }
    {   // the count at the end of a picture: the game's drawing reads it after the loop
        const Look scene{true, false, false, false, false}, control{true, true, false, false, false};
        Skip skip;
        skip.tick(1, scene, 8), skip.start();
        check(skip.tick(0, scene, 8) == 1 && skip.tick(1, scene, 8) == 2 && skip.tick(7, scene, 8) == 8, "in a skip the count asks for one time more");
        check(skip.tick(8, scene, 8) == 8, "at the end of a picture it is the times the world ran");
        check(skip.tick(5, control, 8) == 5, "also when the picture ends early");
    }
    {   // a script waits for time, or for an effect
        const Look scene{true, false, false, false, false};
        Skip skip;
        skip.tick(1, scene, 8);
        check(!skip.blind() && !skip.sparse(), "without a skip everything is drawn");
        skip.start();
        check(skip.blind() && skip.tick(0, scene, 8) == 1 && skip.tick(1, scene, 8) == 2, "nothing is drawn in a skip, and the world runs many times a picture");
        skip.time();
        check(skip.tick(2, scene, 8) == 2 && skip.blind(), "a script waits for time: this was the picture's last step");
        skip.tick(0, scene, 8);
        check(skip.tick(1, scene, 8) == 2, "it does not any more: many again");
        int whole = 0;
        for (int i = 0; i < 160; ++i) skip.turn(), whole += !skip.sparse();
        check(whole == 10, "what only the picture needs is worked out once in 16 turns of the effects, though the world stands still meanwhile");
        whole = 0;
        for (int i = 0; i < 160; ++i) skip.effect(), whole += skip.tick(1, scene, 8) == 2 && (skip.turn(), !skip.sparse());
        check(whole == 160, "at every step while a script waits for an effect, and the steps go on");
        int drawn = 0, steps = 0;
        for (int i = 0; i < 400; ++i) {   // pictures, all of them with a script that waits for time
            for (std::uint32_t done = 0; done < (skip.time(), skip.tick(done, scene, 8)); ++done) ++steps;
            if (i == 90) check(drawn == 0 && steps == 91, "a wait: once a picture, nothing is drawn");
            drawn += !skip.blind();
        }
        check(drawn > 30 && drawn < 45 && steps == 400, "one that takes unusually long: one picture in eight is drawn, for that may be what it waits for");
        skip.tick(1, scene, 8);
        check(skip.blind(), "until it is over");
        skip.stop("stopped");
        check(!skip.blind() && !skip.sparse(), "after a skip everything is drawn");
    }
    {   // no event, nothing to skip: between two maps, at the title
        Skip skip;
        skip.tick(1, Look{}, 8);
        skip.start();
        check(!skip.can() && !skip.on(), "without an event nothing can be skipped");
        const Look choice{true, false, false, true, true};
        skip.tick(1, choice, 8);
        skip.start();
        check(!skip.can() && !skip.on(), "nor from a choice that is up");
    }
    {   // the limits: a scene that never ends though lines come, and one in which nothing goes on
        const Look scene{true, false, false, false, false}, line{true, false, false, true, false}, away{};
        const auto steps = [&](const std::function<Look(std::uint64_t)> &look) {
            Skip skip;
            skip.tick(1, scene, 8), skip.start();
            std::uint64_t n = 0;
            while (skip.on() && n < 10 * Skip::kMost) skip.tick(1, look(n), 8), ++n;
            return std::pair{n, std::string(skip.ended())};
        };
        const auto quiet = steps([&](std::uint64_t) { return scene; }), talk = steps([&](std::uint64_t n) { return n % 1000 ? scene : line; }), maps = steps([&](std::uint64_t n) { return n % 5000 ? scene : away; }), stuck = steps([&](std::uint64_t n) { return n < 10 ? scene : line; });
        check(quiet.first == Skip::kQuiet && quiet.second == "nothing goes on", "a skip ends when nothing goes on for five minutes of the game");
        check(stuck.first == Skip::kQuiet + 11 && stuck.second == "nothing goes on", "also with a window that nothing closes");
        check(talk.first == Skip::kMost && talk.second == "too long", "one with lines goes on, up to 40 minutes");
        check(maps.first == Skip::kMost, "and one that goes from map to map");
        Skip skip;
        const auto run = [&](std::uint32_t n) { for (std::uint32_t i = 0; i < n; ++i) skip.tick(1, scene, 8); };
        skip.tick(1, scene, 8), skip.start();
        run(Skip::kQuiet - 1), skip.silent(true), run(Skip::kQuiet - 1);
        check(skip.on(), "a spoken line that is left out counts as something that goes on");
        run(1);
        check(!skip.on(), "and the five minutes begin again with it");
    }
    {   // what counts as read: a line, and never a choice
        Skip skip;
        Look line{true, false, false, true, false}, choice{true, false, false, true, true}, menu{true, false, true, true, false}, none{true, false, false, false, false};
        check(!skip.confirms(line), "no button without a skip");
        skip.tick(1, none, 8), skip.start();
        check(skip.confirms(line) && !skip.confirms(choice) && !skip.confirms(menu) && !skip.confirms(none), "in a skip for a line that is up, not for a choice, a menu or nothing");
    }
    {   // stopped by the player; a saved state with a count left by a skip
        Game g;
        g.script = {{'w', 1000}};
        Skip skip;
        g.picture(skip, 8);
        skip.start();
        g.picture(skip, 8);
        skip.stop("stopped");
        const std::uint64_t steps = g.steps;
        g.picture(skip, 8);
        check(g.steps == steps + 1, "stopped: once a picture");
        check(Skip{}.tick(0, g.look, 8) == 1, "a new start puts the count right");
    }
    {   // a spoken line is left out whole, or not at all
        Game g;
        g.script = {{'w', 1000}};
        Skip skip;
        check(!skip.silent(true) && !skip.silent(false), "a line outside a skip is spoken");
        g.picture(skip, 8);
        skip.start();
        check(!skip.silent(false), "one that was ready before the skip is started");
        check(skip.silent(true), "one met in the skip is left out");
        skip.stop("stopped");
        check(skip.silent(false), "its start too when the skip ends between the two");
        check(!skip.silent(true) && !skip.silent(false), "and the next one is spoken");
        check(!skip.hush(), "a voice is not stopped without a skip");
        skip.start();
        check(skip.hush() && !skip.hush(), "one that was being spoken when a skip begins is stopped, once");
        skip.silent(true), skip.silent(false);
        check(!skip.hush(), "one that was left out is not");
    }
    {   // the game in a loop of its own (its pause, a menu): the main loop does not come round
        Skip skip;
        Look scene{true, false, false, false, false};
        skip.tick(0, scene, 8), skip.start();
        for (std::uint32_t i = 0; i < 500; ++i) skip.refresh(false);
        check(skip.on(), "a skip goes on while the game loads a map");
        skip.tick(1, scene, 8);
        for (std::uint32_t i = 0; i < Skip::kOwn - 1; ++i) skip.refresh(true), skip.refresh(false);
        check(skip.on(), "and while the main loop takes its time");
        skip.refresh(true);
        check(!skip.on() && std::string(skip.ended()) == "the game does something else", "a skip ends by itself when the main loop does not come round");
        check(!skip.can(), "and nothing can be skipped there");
        skip.start();
        check(!skip.on(), "nor started");
        skip.tick(0, scene, 8);
        check(skip.can(), "but it can once the game is back in the scene");
        skip.start();
        for (std::uint32_t i = 0; i < Skip::kLoop - 1; ++i) skip.refresh(false);
        const bool waited = skip.on();
        skip.refresh(false);
        check(waited && !skip.on(), "nor is a picture that never changes waited for without an end");
        skip.tick(0, scene, 8), skip.start(), skip.refresh(true), skip.stop("stopped");
        check(!skip.finished(), "a skip that is stopped has not finished its scene");
        check(!skip.on() && skip.tick(3, scene, 8) == 3, "stopped between two steps of the world: the count ends there");
        Look asked = scene;
        asked.asked = true;
        skip.start(), skip.tick(1, asked, 8);
        check(!skip.on() && std::string(skip.ended()) == "a menu opens", "a menu that is asked for in a skip ends it before it opens");
        skip.tick(0, asked, 8);
        check(skip.can(), "one asked for by the skip's own button does not stand in its way");
        skip.start(), skip.tick(1, asked, 8);
        check(skip.on(), "nor end it");
    }
    {   // the sound's fades
        Skip skip;
        const Look scene{true, false, false, false, false};
        skip.tick(0, scene, 8);
        check(!skip.brief(240), "a fade takes its time while the scene is watched");
        for (int i = 0; i < 100; ++i) skip.refresh(true), skip.tick(0, scene, 8);
        skip.start();
        std::uint32_t slow = 0;
        while (slow < 1000 && skip.tick(1, scene, 8) == 1) skip.refresh(true), ++slow;
        check(slow == 140 + Skip::kFadeMore, "one that is under way when a skip begins is waited for");
        check(skip.brief(240) && skip.tick(1, scene, 8) == 2, "in the skip a fade takes no time");
    }
    {   // the sound side's time
        Skip skip;
        const Look scene{true, false, false, false, false};
        const auto pictures = [&](int n) { for (int i = 0; i < n; ++i) for (std::uint32_t done = 0; done < skip.tick(done, scene, 8); ++done) {} };
        pictures(10);
        check(!skip.owed(), "a scene that is watched owes the sound nothing");
        skip.start(), pictures(10);
        const std::uint32_t owed = skip.owed();
        check(owed == 10 * 7 * 2 && !skip.owed(), "a skipped one the steps beyond one a picture, two refreshes each, once");
        pictures(500);
        check(skip.owed() == Skip::kOwedMost, "within limits");
        pictures(1), skip.stop("stopped");
        check(skip.owed() == 14, "also when it is over");
    }
    {   // a picture in the middle of a skip
        Skip skip;
        skip.tick(0, Look{true, false, false, false, false}, 8), skip.start();
        const bool before = skip.blind();
        skip.draw(true);
        const bool wanted = skip.blind();
        skip.draw(false);
        check(before && !wanted && skip.blind(), "a picture that is wanted in a skip is drawn");
    }
    {   // the count of the main loop
        ps2::scene::Count count;
        bool left = true;
        for (const std::uint8_t is : {1, 2, 5}) left &= count.write(false, 0, 1, is) < 0 && count.write(false, 1, 1, is) < 0;
        check(left, "without a skip the count is never written");
        check(count.write(true, 0, 1, 2) == 1 && count.write(true, 1, 2, 1) == 2 && count.write(true, 2, 2, 2) == 2, "in a skip it is");
        check(count.write(false, 2, 2, 2) == 2 && count.write(false, 0, 1, 2) == 2 && count.write(false, 0, 1, 2) < 0, "after it the game's own is put back, once");
        count.loaded();
        check(count.write(false, 0, 1, 32) == 1 && count.write(false, 0, 1, 1) < 0, "and a count that a skip left in a saved state is put right");
    }
    {   // the black, until a new picture is there
        using ps2::scene::Veil;
        Veil veil;
        std::uint64_t shown = 0;
        veil.refresh(false, 0);
        check(!veil.down(), "no black without a skip");
        for (int i = 0; i < 10; ++i) veil.refresh(true, shown ^= 1);
        check(veil.down(), "black in a skip");
        veil.refresh(false, shown), veil.refresh(false, shown ^= 1), veil.refresh(false, shown), veil.refresh(false, shown ^= 1), veil.refresh(false, shown);
        check(veil.down(), "and after it, while the game shows what it had");
        veil.refresh(false, shown ^= 1);
        check(!veil.down(), "until it has turned to pictures of its own");
        veil.refresh(true, shown);
        for (std::uint32_t i = 0; i < Veil::kMost - 1; ++i) veil.refresh(false, shown);
        const bool waited = veil.down();
        veil.refresh(false, shown);
        check(waited && !veil.down(), "or for two seconds, where the picture never changes");
        veil.refresh(true, shown), veil.refresh(false, shown ^= 1), veil.refresh(false, shown ^= 1), veil.again(), veil.refresh(false, shown ^= 1);
        check(veil.down(), "another moment that is loaded has to show its own");
    }
    {   // the player's hands
        ps2::scene::Hands hands;
        const auto take = [&](bool black, std::uint16_t pressed) { hands.take(black, pressed); return pressed; };
        check(take(false, 0x4000) == 0x4000, "the game gets what is pressed");
        check(take(true, 0x4000) == 0 && take(true, 0) == 0 && take(true, 0x4008) == 0, "but nothing while it is black");
        check(take(false, 0x4008) == 0 && take(false, 0x4028) == 0x20, "a button still held afterwards is no new press, another one is");
        check(take(false, 0x0008) == 0 && take(false, 0x4008) == 0x4000 && take(false, 0) == 0 && take(false, 8) == 8, "and it counts again once it was let go");
        std::uint16_t none = 0;
        check(hands.take(true, none) && !hands.take(false, none), "the sticks are at rest in the black only");
    }
    {   // each reason to keep the buttons back has an end
        using ps2::scene::Hold;
        Hold hold;
        const auto refresh = [&](std::uint32_t times, bool over, bool hidden, bool black) { for (std::uint32_t n = 0; n < times; ++n) hold.refresh(over, hidden, black); return hold.on(); };
        check(!refresh(1, false, false, false), "the game has its buttons");
        hold.wish();
        check(refresh(1, false, false, false) && hold.wished(), "not from the wish to skip on");
        check(!refresh(Hold::kHeld, false, false, false) && hold.wished(), "but only for a moment: the wish stays, the buttons are back");
        check(!refresh(Hold::kWish, false, false, false) && !hold.wished(), "and it does not stay for good");
        hold.wish();
        check(!refresh(1, true, false, false) && !hold.wished(), "nor where no skip can come of it");
        check(refresh(5000, false, true, true), "a long skip keeps them back");
        check(refresh(20, true, false, true) && !refresh(1, true, false, false), "until its black is over");
        check(refresh(20, true, false, true) && !refresh(Hold::kBlack, true, false, true), "and a black that the window never ends does not count for long");
    }
    {   // the wish to skip while the game loads a map, or opens its pause: the main loop stands still in both
        const auto wish = [](bool pause, std::uint32_t after) {
            Skip skip;
            ps2::scene::Hold hold;
            const Look scene{true, false, false, false, false};
            skip.tick(0, scene, 8);
            bool held = false;
            for (std::uint32_t f = 0; f < 80; ++f) {
                if (f == after) hold.wish();
                skip.refresh(pause && f % 2 == 0), hold.refresh(skip.over(), false, false);
                held = f > after + ps2::scene::Hold::kHeld && hold.on();
            }
            for (int picture = 0; picture < 3; ++picture) {
                if (hold.wished() && skip.can()) hold.forget(), skip.start();
                skip.tick(0, scene, 8);
            }
            return std::pair{skip.on(), held};
        };
        check(wish(false, 3) == std::pair{true, false} && wish(false, 24) == std::pair{true, false}, "a wish while a map loads: the skip begins when it is there, and the buttons were back meanwhile");
        check(wish(true, 0) == std::pair{false, false} && wish(true, 20) == std::pair{false, false}, "a wish as the pause opens is forgotten");
    }
    {   // a game with a pause that is a loop of its own, and a player who presses anything around the beginning of a skip: whatever comes of it, the game gets its buttons again
        constexpr std::uint16_t kStart = 8, kSkip = 0x1000, kConfirm = 0x4000;
        std::uint32_t seed = 1;
        const auto random = [&](std::uint32_t below) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % below; };
        int deaf = 0, paused = 0, skips = 0;
        for (int game = 0; game < 3000; ++game) {
            Skip skip;
            ps2::scene::Veil veil;
            ps2::scene::Hold hold;
            ps2::scene::Hands hands;
            Look scene{true, false, false, false, false};
            bool pause = false, black = false, asked = false;
            int black_left = 0, prompt = 0;
            std::uint16_t before = 0, pressed = 0, got = 0;
            std::uint64_t shown = 0;
            const int events = 2 + static_cast<int>(random(5));
            int left = events, until = 0;
            for (int f = 0; f < 900; ++f) {   // refreshes
                if (f >= 30 && left && f >= until) {
                    pressed = pressed ? std::uint16_t{0} : std::uint16_t(random(5) < 3 ? kSkip : random(2) ? kStart : kConfirm);
                    until = f + 1 + static_cast<int>(random(12)), left -= !pressed;
                }
                const bool last = f > 700;   // long after the last of them: Start twice
                if (last) pressed = f % 60 < 4 ? kStart : std::uint16_t{0};
                // the window: the skip's button, twice within two seconds
                bool wish = false;
                if (pressed & kSkip && !(before & kSkip)) {
                    if (skip.on()) skip.stop("stopped");
                    else if (prompt && skip.can()) wish = true, prompt = 0;
                    else if (skip.can()) prompt = 100;
                }
                before = pressed, prompt -= prompt > 0;
                std::uint16_t game_has = pressed;
                hands.take(hold.on() || wish, game_has);
                if (wish) hold.wish();
                if (game_has & kStart && !(got & kStart)) {   // Start: the pause is asked for, or closed
                    if (pause) pause = false; else asked = true;
                    paused += pause || asked;
                    if (last && f < 800) ++deaf;   // (counted down below: it was heard)
                }
                got = game_has;
                if (f % 2 == 0) {   // a picture
                    shown ^= 1;
                    if (!pause) {
                        scene.asked = asked;
                        for (std::uint32_t done = 0;; ++done) {
                            if (!done && hold.wished() && skip.can() && !scene.asked) hold.forget(), skip.start(), skips += skip.on();
                            if (done >= skip.tick(done, scene, 32)) break;
                        }
                        if (asked) pause = true, asked = false;
                    }
                }
                skip.refresh(f % 2 == 0);
                veil.refresh(skip.on(), shown);
                if (skip.on() || veil.down()) black = true, black_left = 20;
                else if (black && !--black_left) black = false;
                hold.refresh(skip.over(), skip.on() || veil.down(), black);
                if (f == 400 && skip.on()) skip.stop("the scene is over");
            }
            --deaf, --deaf;   // (Start came through both times)
        }
        check(skips > 300 && paused > 300, "a player who presses anything: skips, pauses and both");
        check(deaf == 0, "and always gets the buttons back");
    }
    std::printf("%d wrong\n", g_bad);
    return g_bad != 0;
}
