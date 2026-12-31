// No game data: checks that saves of a game's Steam version go onto a memory card and back (runtime/src/iop/steam_format.hpp, card_files.hpp,
// steam_saves.cpp). The saves are made up here: a header, a state of made-up bytes, a check that fits. Both ways, what each side adds,
// damaged files, two saves that both went on, other games' saves under the same number, full cards, and that nothing is ever written over
// without a copy. Build: ninja
// ps2steamsavestest, run build/.../ps2steamsavestest [work folder] (prints "steam saves test: all N checks passed", or the ones that failed).
#include "iop/sio2.hpp"
#include "iop/steam_format.hpp"
#include "ps2/os.hpp"
#include "ps2/steam_saves.hpp"
#include "ps2/system.hpp"

#include <cstdio>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <share.h>
#endif

namespace {
namespace fs = std::filesystem;
namespace saves = ps2::iop::saves;
namespace steam = ps2::iop::saves::steam;
using saves::Bytes;
using saves::CardFiles;

int failed = 0, checks = 0;
void check(bool ok, const std::string &message) {
    ++checks;
    if (!ok) ++failed, std::fprintf(stderr, "FAIL: %s\n", message.c_str());
}

const char kNames[] = "names BETEST-00001 BETEST-00002 BITEST-00003\nfolder AB01##\nbyte 4\nslots 9\nbit TEST-00003 0x300 0x01 0x40 0x7C0 0x1A 0x1F\n";
const char kSteam[] = "# a made-up game\nhome MAKER/THE GAME & CO/ONE\nfile sav_###\nslots 0 12\nsize 0xC00\nsave 0x800\ncheck 0x40 0x7C0 0x1A\nslot 4 1\n"
                      "language 0x0C\nnames 0x400 3 20\nletters 9 10\nplayed 0xE8 0x0000FFFF\nmaps 0xFA 393\ndisc BETEST-00001 1\ndisc BETEST-00002 2\ndisc BITEST-00003 0\nlink steam.dat\n"
                      "grows 0xFC 4\ngrows 0x480 4\ngrows 0x488 2 3 4\nkept 0x4A0 32\nkept 0x4C1 1 16 2\npeople 0x500 2 0x40 0 4 8\ngear 0x5A0 20 8 3 2 3\nhistory 0x480 30\ntime 0x10\nnear 40 0xFC 4\n";
constexpr std::uint32_t kName = 0x400, kState = 0x200, kBattles = 0x480, kSeen = 0x4A0, kPeople = 0x500, kGear = 0x5A0;
constexpr std::uint64_t kHere = 0x1234567890ull, kThere = 0x99ull;  // two folders of Steam's saves
constexpr std::time_t kWhen = 1700000000;

steam::Rules g_rules;
fs::path g_work;

void write_file(const fs::path &p, const std::string &text) { std::ofstream(p, std::ios::binary) << text; }
void write_file(const fs::path &p, const Bytes &b) { std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size())); }
Bytes read_file(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
std::string rules_say(const std::string &text, steam::Rules &r) {
    const fs::path p = g_work / "steam-test.txt";
    write_file(p, text);
    return steam::read_rules(ps2::os::utf8(p), r);
}

void set32(Bytes &b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> i * 8);
}
// a file as the Steam version writes it. Each seed is a game of its own: other numbers, other things seen
steam::File made(int number, unsigned seed, std::uint32_t time, int language = 1, std::time_t when = kWhen) {
    steam::File f;
    f.number = number, f.changed = when, f.data.assign(0xC00, 0);
    for (std::size_t i = 0x40; i < 0x7FC; ++i) f.data[i] = static_cast<std::uint8_t>((i * 37 + seed * 101 + (i >> 5)) & 0xFE);
    f.data[0] = 7, f.data[4] = 1, f.data[0x0C] = static_cast<std::uint8_t>(language), f.data[0x1D] = 1;
    f.data[0xFA] = 7, f.data[0xFB] = 1;
    set32(f.data, 0x10, time), set32(f.data, 0xFC, time), set32(f.data, 0xE8, number ? 0xFFFFu : 0x00007F27u);
    for (std::size_t i = 0; i < 3; ++i) {
        std::uint8_t *name = f.data.data() + kName + i * 20;
        std::memset(name, 0, 20);
        const std::uint8_t text[] = {0x63, 0x78, 0x73, 0x84, static_cast<std::uint8_t>(0x80 + i)};
        std::memcpy(name, text, 5);
        if (language >= 9) saves::steam::turn_letters(name, 18, false);
        name[18] = static_cast<std::uint8_t>(language), name[19] = 1;
    }
    std::memcpy(f.data.data() + 0x20, f.data.data() + kName, 6);
    set32(f.data, kBattles, 200 + seed);
    for (std::uint32_t i = 0; i < 3; ++i) set32(f.data, 0x488 + i * 4, 0xAB000000u | (1000 + seed * 3 + i));  // (two of the four bytes are the number)
    for (std::uint32_t i = 0; i < 2; ++i) set32(f.data, kPeople + i * 0x40, 90 + seed), set32(f.data, kPeople + i * 0x40 + 4, 9000 + seed * 977), set32(f.data, kPeople + i * 0x40 + 8, 300 + seed * 7);
    for (std::uint32_t i = 0; i < 20; ++i) f.data[kGear + i * 8 + 2] = i < 8, f.data[kGear + i * 8 + 3] = 0;   // (eight pieces, three of them everybody's)
    unsigned next = seed + 1;
    for (std::uint32_t i = 0; i < 64; ++i) next = next * 1103515245u + 12345u, f.data[kSeen + i] = static_cast<std::uint8_t>(next >> 16);
    steam::put_crc(g_rules, f.data);
    return f;
}
Bytes new_card() {
    Bytes card;
    CardFiles::format(card, steam::date_of(kWhen));
    return card;
}
bool whole(const Bytes &card) { return ps2::iop::sio2::card_problem(card.data(), card.size()).empty(); }

struct Seen {  // the saves of a card
    std::vector<steam::CardSave> all;
    explicit Seen(Bytes &card) {
        CardFiles c;
        if (c.open_card(card.data(), card.size())) all = steam::card_saves(g_rules, saves::all(), c);
    }
    const steam::CardSave *of(const std::string &name) const {
        for (const steam::CardSave &s : all) if (s.name == name) return &s;
        return nullptr;
    }
};
steam::Report in(Bytes &card, const std::vector<steam::File> &files, bool newest = false, std::uint64_t folder = kHere) {
    steam::Report out;
    check(steam::import(g_rules, saves::all(), card, folder, files, newest, out) && whole(card), "an import leaves a whole card");
    return out;
}
steam::Report out(Bytes &card, std::vector<steam::File> &files, bool newest = false, std::vector<int> *numbers = nullptr, std::uint64_t folder = kHere, int refuse = -1) {  // `files`: with what is written; refuse: a number that cannot be
    steam::Report report;
    std::vector<steam::File> writes;
    const auto write = [&](const steam::File &f) { return f.number == refuse ? std::string("it is refused") : (writes.push_back(f), std::string()); };
    check(steam::export_(g_rules, saves::all(), card, folder, files, newest, write, report) && whole(card), "an export leaves a whole card");
    for (const steam::File &w : writes) {
        check(steam::wrong_with(g_rules, w.data, true).empty(), "every file that is written is a whole save");
        if (numbers) numbers->push_back(w.number);
        bool there = false;
        for (steam::File &f : files) if (f.number == w.number) f = w, there = true;
        if (!there) files.push_back(w);
    }
    return report;
}
// Some more of a game: battles, a character who grew (the other did not fight), something seen
void more(Bytes &b) {
    set32(b, kBattles, saves::u32(b.data() + kBattles) + 1), set32(b, kPeople, saves::u32(b.data() + kPeople) + 1), set32(b, kPeople + 4, saves::u32(b.data() + kPeople + 4) + 500), ++b[0x488];
    for (std::uint32_t i = 0; i < 32; ++i) if (b[kSeen + i] != 0xFF) { b[kSeen + i] |= static_cast<std::uint8_t>(b[kSeen + i] + 1); break; }
}
// The game on the card's side goes on from a save, and saves over it: its own header, more time played, something done
void play(Bytes &card, const std::string &name, std::uint32_t time, std::uint8_t done, std::time_t when, const char *renamed = nullptr) {
    CardFiles c;
    c.open_card(card.data(), card.size());
    std::uint8_t *folder = c.folder(name);
    Bytes b;
    if (!folder || !c.read(folder, name, b)) return check(false, "there is no " + name + " to play on");
    more(b), b[0x0C] = 0, b[kState] = done, set32(b, 0x10, time), set32(b, 0xFC, time);
    if (renamed) std::memset(b.data() + kName + 20, 0, 18), std::memcpy(b.data() + kName + 20, renamed, std::strlen(renamed));
    steam::put_crc(g_rules, b);
    c.write(folder, name, b, steam::date_of(when));
}
void go_on(steam::File &f, std::uint32_t time, std::uint8_t done, std::time_t when) {  // and the Steam version
    more(f.data), f.data[kState] = done, f.changed = when, set32(f.data, 0x10, time), set32(f.data, 0xFC, time);
    steam::put_crc(g_rules, f.data);
}

void test_rules() {
    steam::Rules r;
    check(rules_say(kSteam, r).empty() && r.home == "MAKER/THE GAME & CO/ONE" && r.last == 12 && r.discs.size() == 3 && r.letters.size() == 2, "the list is read");
    check(!rules_say(std::string(kSteam) + "colour 3\n", r).empty(), "a line nobody knows is refused");
    check(!rules_say(std::string(kSteam) + "file sav_##\n", r).empty(), "a file without ### is refused");
    check(!rules_say(std::string(kSteam) + "save 0xD00\n", r).empty(), "a save longer than its file is refused");
    check(!rules_say(std::string(kSteam) + "names 0x7F0 3 20\n", r).empty(), "names past the check are refused");
    check(!rules_say("slots 0 12\n", r).empty(), "a list with next to nothing is refused");
    check(!steam::read_rules(ps2::os::utf8(g_work / "none.txt"), r).empty(), "a list that is not there");
}

void test_dates() {
    bool good = true;
    for (std::time_t t = 86400; t < 4000000000; t += 86400 * 11 + 12345) good = good && steam::time_of(steam::date_of(t)) == t;
    check(good, "a time becomes a date and the same time again");
    const saves::Date d = steam::date_of(1700000000);  // 2023-11-14 22:13:20 UTC, the 15th at 7:13:20 in Japan
    check(d.raw[1] == 20 && d.raw[2] == 13 && d.raw[3] == 7 && d.raw[4] == 15 && d.raw[5] == 11 && d.raw[6] == (2023 & 255) && d.raw[7] == 2023 >> 8, "and it is Japan's");
    check(steam::time_of(saves::Date{}) == 0, "no date at all");
}

void test_card() {
    Bytes card = new_card();
    CardFiles c;
    check(whole(card) && c.open_card(card.data(), card.size()) && c.folders().empty() && c.free_clusters() == 8134, "an empty card");
    Bytes big(5000), other(1024);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 7);
    bool good = true;
    for (int i = 0; i < 9; ++i) {
        const std::string name = "SAVE" + std::to_string(i);
        std::uint8_t *f = c.make_folder(name, steam::date_of(kWhen + i));
        good = good && f && c.write(f, name, big, steam::date_of(kWhen)) && c.write(f, "small", Bytes(3, 9), steam::date_of(kWhen)) && c.write(f, "third", other, steam::date_of(kWhen));
    }
    Bytes back;
    for (int i = 0; i < 9; ++i) {
        std::uint8_t *f = c.folder("SAVE" + std::to_string(i));
        good = good && f && saves::u32(f + 4) == 5 && c.read(f, "SAVE" + std::to_string(i), back) && back == big && c.read(f, "small", back) && back == Bytes(3, 9) && c.read(f, "third", back) && back == other;
    }
    check(good && whole(card) && c.folders().size() == 9, "nine folders of three files, read back");
    const std::uint32_t free = c.free_clusters();
    check(c.write(c.folder("SAVE4"), "SAVE4", other, steam::date_of(kWhen)) && c.free_clusters() == free + 4, "a shorter file gives its clusters back");
    check(c.write(c.folder("SAVE4"), "SAVE4", big, steam::date_of(kWhen)) && c.free_clusters() == free && c.read(c.folder("SAVE4"), "SAVE4", back) && back == big, "and takes them again");
    const Bytes nine = card;
    const std::uint32_t before = c.free_clusters();
    check(c.remove_folder("SAVE3") && !c.remove_folder("SAVE3") && c.folders().size() == 8 && whole(card) && c.free_clusters() == before + 5 + 1 + 1 + 3, "a save is removed, its clusters are free");
    std::uint8_t *again = c.make_folder("SAVE3", steam::date_of(kWhen + 3));
    check(again && c.write(again, "SAVE3", big, steam::date_of(kWhen)) && c.write(again, "small", Bytes(3, 9), steam::date_of(kWhen)) && c.write(again, "third", other, steam::date_of(kWhen)) && c.folders().size() == 9 && c.free_clusters() == before && saves::u32(c.page(82) + 4) == 11, "and its place in the card's folder is used again");
    card = nine;
    check(!c.write(c.folder("SAVE4"), "SAVE4", Bytes(9000000), steam::date_of(kWhen)), "a file bigger than the card is refused");
}

void test_there_and_back() {
    Bytes card = new_card();
    const std::vector<steam::File> files = {made(0, 1, 500), made(1, 2, 100), made(2, 3, 200, 2), made(5, 4, 300, 0)};
    std::vector<steam::File> with_tail = files;
    with_tail[1].data[0xA00] = 0x55;  // (a mod's: after what the check covers)
    steam::Report r = in(card, with_tail);
    check(r.added == 4 && r.moved() == 4, "four saves come in");
    Seen s(card);
    const steam::CardSave *a = s.of("BETEST-00001AB0100");
    check(a && s.of("BETEST-00002AB0101") && s.of("BITEST-00003AB0104") && s.of("BETEST-00001AB0102"), "under the disc of their language, with their number; the game's own in the first gap");
    check(a && a->data.size() == 0x800 && a->data[4] == 0 && a->wrong.empty() && a->changed == kWhen, "as long as the game's, with its slot and its date");
    check(s.of("BETEST-00002AB0101") && s.of("BETEST-00002AB0101")->data[4] == 1, "(the slot of another)");
    const Bytes was = card;
    r = in(card, with_tail);
    check(r.same == 4 && !r.moved() && card == was, "the same again: nothing to do, not a byte of the card changes");
    std::vector<steam::File> empty;
    std::vector<int> numbers;
    r = out(card, empty, false, &numbers);
    check(r.added == 4 && numbers.size() == 4, "all go to an empty folder");
    for (const steam::File &f : empty)
        for (const steam::File &o : with_tail)
            if (f.number == o.number || (o.number == 0 && f.number == 3)) check(f.data == o.data && f.changed == o.changed, "byte for byte the file it was, " + std::to_string(o.number));
    check(std::find(numbers.begin(), numbers.end(), 0) == numbers.end(), "the game's own save is never written");
    std::vector<steam::File> there = with_tail;
    r = out(card, there);
    check(!r.moved() && r.same == 4, "and nothing goes where all of it is already");
}

void test_played_on() {
    Bytes card = new_card();
    std::vector<steam::File> files = {made(0, 9, 50), made(1, 2, 100)};
    files[1].data[0x900] = 0x77;
    const Bytes before = files[1].data;
    in(card, files);
    play(card, "BETEST-00001AB0100", 160, 0x42, kWhen + 1000, "\x5A\x73");
    steam::Report r = out(card, files);
    const Bytes &now = files[1].data;
    check(r.updated == 1 && r.added == 0 && r.same == 1, "played on on the card: Steam's file is brought up to date");
    check(now[kState] == 0x42 && saves::u32(now.data() + 0x10) == 160 && now[4] == 1 && now[0x0C] == 1 && now[0x900] == 0x77 && files[1].changed == kWhen + 1000, "with what was done, Steam's own bytes, and when");
    check(saves::u32(now.data() + 0xE8) == 0xFFFF, "no music left over");
    check(!std::memcmp(now.data() + kName, before.data() + kName, 20) && now[kName + 20] == 0x5A && now[kName + 39] == 0 && now[kName + 38] == 1 && !std::memcmp(now.data() + kName + 40, before.data() + kName + 40, 20),
          "a name the player gave is no more the game's own; the others still are");
    r = out(card, files);
    check(!r.moved() && r.same == 2, "again: nothing to do");
    r = in(card, files);
    check(!r.moved() && r.same == 2, "nor the other way");

    // the Steam version goes on from there, then the card, then both
    go_on(files[1], 200, 0x43, kWhen + 2000);
    r = in(card, files);
    check(r.updated == 1 && !r.added && Seen(card).of("BETEST-00001AB0100")->data[kState] == 0x43 && Seen(card).all.size() == 2, "played on in Steam: the card's save is brought up to date");
    play(card, "BETEST-00001AB0100", 250, 0x44, kWhen + 3000), go_on(files[1], 260, 0x45, kWhen + 4000);
    Bytes one = card, two = card, three = card;
    r = in(card, files);
    check(r.kept_both == 1 && r.added == 1 && Seen(card).all.size() == 3 && Seen(card).of("BETEST-00001AB0100")->data[kState] == 0x44, "both went on: both are kept");
    std::vector<steam::File> more = files;
    r = out(card, more);
    check(r.added == 1 && !r.updated && more.size() == 3 && more[1].data == files[1].data && more[2].number == 2 && more[2].data[kState] == 0x44, "and the card's gets a file of its own");
    r = in(one, files, true);
    check(r.updated == 1 && !r.added && Seen(one).of("BETEST-00001AB0100")->data[kState] == 0x45, "the newest of the two when asked: Steam's");
    play(two, "BETEST-00001AB0100", 251, 0x46, kWhen + 5000);
    r = in(two, files, true);
    check(r.older == 1 && !r.moved() && Seen(two).of("BETEST-00001AB0100")->data[kState] == 0x46, "or the card's");
    more = files;
    r = out(two, more, true);
    check(r.updated == 1 && more.size() == 2 && more[1].data[kState] == 0x46, "which then goes over Steam's");
    more = files;
    r = out(three, more, true);
    check(r.older == 1 && !r.moved() && more[1].data == files[1].data, "an older one does not");
    more = files;
    r = out(three, more);
    check(r.kept_both == 1 && r.added == 1 && more.size() == 3 && more[1].data == files[1].data, "without asking for it, a file of its own");

    // another game in the same place: less time played
    card = new_card(), files = {made(3, 5, 1000)}, in(card, files);
    play(card, "BETEST-00001AB0102", 5, 0x50, kWhen + 100);
    more = files, r = out(card, more);
    check(r.added == 1 && !r.updated && more[0].data == files[0].data && more[1].number == 1, "a new game saved over an old one does not go over the old one's file");
    card = new_card(), in(card, files), go_on(files[0], 7, 0x51, kWhen + 200);
    r = in(card, files);
    check(r.added == 1 && !r.updated && Seen(card).all.size() == 2, "nor the other way");

    // the Steam version's own save
    card = new_card(), files = {made(0, 6, 1000)}, in(card, files), go_on(files[0], 1100, 0x52, kWhen + 300);
    r = in(card, files);
    check(r.updated == 1 && Seen(card).all.size() == 1, "the game's own save is brought up to date on the card");
    play(card, Seen(card).all[0].name, 1200, 0x53, kWhen + 400), more = files, r = out(card, more);
    check(r.added == 1 && more.size() == 2 && more[0].data == files[0].data && more[1].number == 1, "and goes back as one of the player's");
    play(card, Seen(card).all[0].name, 1300, 0x54, kWhen + 500), r = out(card, more);
    check(r.updated == 1 && more.size() == 2 && more[1].data[kState] == 0x54, "that one from then on");
}

void test_from_the_card() {  // saves that were never in the Steam version
    Bytes card = new_card();
    CardFiles c;
    c.open_card(card.data(), card.size());
    int slot = 0;
    for (const char *name : {"BETEST-00002AB0100", "BITEST-00003AB0101", "BITEST-00003AB0102", "BEOTHER-0001AB0103"}) {
        Bytes b = made(1, 20 + static_cast<unsigned>(slot), 100).data;
        b.resize(0x800), b[4] = static_cast<std::uint8_t>(slot), b[0x0C] = 0, set32(b, 0xE8, 0);
        for (std::size_t i = 0; i < 3; ++i) b[kName + i * 20 + 18] = b[kName + i * 20 + 19] = 0;
        if (slot == 2) b[0x300] |= 1;
        steam::put_crc(g_rules, b);
        c.write(c.make_folder(name, steam::date_of(kWhen)), name, b, steam::date_of(kWhen + slot)), ++slot;
    }
    std::vector<steam::File> files = {made(2, 3, 100)};
    steam::Report r = out(card, files);
    check(r.added == 3 && files.size() == 4 && files[1].number == 1 && files[2].number == 3 && files[3].number == 4, "three saves get the free numbers; another game's is left alone");
    check(files[1].data[0x0C] == 2 && files[2].data[0x0C] == 0 && files[3].data[0x0C] == 1, "with the language of their disc, or the one the save says");
    check(files[1].data[kName + 18] == 1 && files[2].data[kName + 18] == 0 && !files[1].data[kName + 19] && saves::u32(files[1].data.data() + 0xE8) == 0xFFFF && files[1].data[4] == 1, "and what the Steam version wants to know");
    r = out(card, files);
    check(!r.moved() && r.same == 3, "once is enough");
    files.erase(files.begin() + 2);
    std::vector<int> numbers;
    r = out(card, files, false, &numbers);
    check(r.added == 1 && numbers == std::vector<int>{3}, "a file that is gone comes back under its number");
    // a card and files that have the same saves without knowing it
    card = new_card(), c.open_card(card.data(), card.size());
    Bytes b = steam::to_card(g_rules, files[0].data, 5, *std::make_unique<steam::Link>());
    c.write(c.make_folder("BETEST-00001AB0105", steam::date_of(kWhen)), "BETEST-00001AB0105", b, steam::date_of(kWhen));
    Bytes copy = card;
    check(in(copy, files).same == 1 && Seen(copy).all.size() == files.size(), "a save that is on the card already is not brought a second time");
}

void test_letters() {
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 2, 100, 9)};
    in(card, files);
    const steam::CardSave s = Seen(card).all.at(0);
    check(s.wrong.empty() && s.data[kName] == 0x63 && s.data[kName + 1] == 0x78 && s.data[0x20] == 0x63 && files[0].data[kName] == 0x6D, "letters that stand somewhere else in the font are put right for the card");
    std::vector<steam::File> back;
    out(card, back);
    check(back.size() == 1 && back[0].data == files[0].data, "and back byte for byte");
    play(card, s.name, 150, 0x42, kWhen + 10, "\x63\x3C");
    out(card, files);
    check(files[0].data[kName] == 0x6D && files[0].data[kName + 19] == 1 && files[0].data[kName + 20] == 0x63 && files[0].data[kName + 38] == 1 && files[0].data[0x20] == 0x6D, "a new name says whose letters it has");
    bool good = true;
    for (int c = 1; c < 256; ++c) {
        const bool used = (c >= 0x50 && c < 0x6A) || (c >= 0x70 && c < 0x8A) || c == 0x3C || c == 0x6A || c == 0x6C;
        if (used) good = good && steam::letter(steam::letter(static_cast<std::uint8_t>(c), false), true) == c;
    }
    check(good, "every letter there and back");
}

void test_damage_and_room() {
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 1, 100), made(2, 2, 100), made(3, 3, 100)};
    files[0].data[kState] ^= 1, files[0].wrong = steam::wrong_with(g_rules, files[0].data, true);
    files[1].data.resize(700), files[1].wrong = steam::wrong_with(g_rules, files[1].data, true);
    check(!files[0].wrong.empty() && !files[1].wrong.empty() && steam::wrong_with(g_rules, files[2].data, true).empty(), "a wrong bit and a short file are found");
    Bytes half = files[2].data;
    half[0x1A] ^= 1;
    check(!steam::wrong_with(g_rules, half, true).empty() && !steam::wrong_with(g_rules, Bytes(0xC00, 0), true).empty(), "so are the check's second place, and a file of zeros");
    steam::Report r = in(card, files);
    check(r.damaged == 2 && r.added == 1, "they are left out, and the rest goes on");
    {   // a damaged save on the card: not exported, not written over
        CardFiles c;
        c.open_card(card.data(), card.size());
        const std::string name = "BETEST-00001AB0102";
        Bytes b;
        c.read(c.folder(name), name, b), b[kState] ^= 1, c.write(c.folder(name), name, b, steam::date_of(kWhen));
        std::vector<steam::File> none;
        check(out(card, none).damaged == 1 && none.empty(), "a damaged save does not leave the card");
        const steam::File next = [] { steam::File f = made(3, 3, 100); go_on(f, 200, 1, kWhen + 1); return f; }();
        check(in(card, {next}).added == 1 && Seen(card).all.size() == 2, "nor is it written over");
    }
    steam::File far = made(4, 4, 100);
    far.data[0xFA] = 0x89, steam::put_crc(g_rules, far.data);
    check(in(card, {far}).damaged == 1, "nor does a save come in from a place only the Steam version has");
    std::vector<steam::File> many;
    for (int i = 0; i <= 12; ++i) many.push_back(made(i, 40 + static_cast<unsigned>(i), 100));
    card = new_card(), r = in(card, many);
    check(r.added == 9 && r.full == 4 && Seen(card).all.size() == 9, "the game's list is full: the rest is left out");
    std::vector<steam::File> others;
    for (int i = 0; i <= 12; ++i) others.push_back(made(i, 80 + static_cast<unsigned>(i), 100));
    const std::size_t had = others.size();
    r = out(card, others);
    check(r.full == 9 && !r.same && !r.moved() && others.size() == had, "no free number: nothing is written over, and nobody is told it is there");
    card = new_card();
    CardFiles c;
    c.open_card(card.data(), card.size());
    c.write(c.make_folder("BIG", steam::date_of(kWhen)), "BIG", Bytes(8128 * 1024), steam::date_of(kWhen));
    const Bytes was = card;
    r = in(card, {made(1, 1, 100)});
    check(r.full == 1 && card == was, "a full card is left as it is");

    // whatever is in a card or in the small file, nothing breaks
    card = new_card(), in(card, many);
    unsigned seed = 1;
    const auto next = [&] { return seed = seed * 1103515245u + 12345u, seed >> 8; };
    for (int round = 0; round < 300; ++round) {
        Bytes bad = card;
        for (int i = 0; i < 40; ++i) bad[next() % (400 * 528)] = static_cast<std::uint8_t>(next());
        steam::Report report;
        std::vector<steam::File> writes, there = {many[1], many[2]};
        steam::import(g_rules, saves::all(), bad, kHere, others, round & 1, report);
        steam::export_(g_rules, saves::all(), bad, kHere, there, round & 1, [&](const steam::File &f) { writes.push_back(f); return std::string(); }, report);
        for (const steam::File &w : writes) if (!steam::wrong_with(g_rules, w.data, true).empty()) check(false, "a damaged card gives a damaged file");
    }
    check(true, "300 spoiled cards");
}

// A game in which everything was done: nothing is missing in it, and no number is lower than in any other
void finish(Bytes &b) {
    set32(b, 0x10, 999999), set32(b, 0xFC, 999999), set32(b, kBattles, 3000);
    for (std::uint32_t i = 0; i < 3; ++i) b[0x488 + i * 4] = b[0x489 + i * 4] = b[0x48A + i * 4] = 0xFF;
    for (std::uint32_t i = 0; i < 2; ++i) for (std::uint32_t k = 0; k < 3; ++k) set32(b, kPeople + i * 0x40 + k * 4, 5000000 + i * 10 + k);
    for (std::uint32_t i = 0; i < 64; ++i) b[kSeen + i] = 0xFF;
    steam::put_crc(g_rules, b);
}
void test_past() {
    using steam::Past;
    const auto at = [](unsigned seed) { return made(1, seed, 100).data; };
    const auto says = [](const Bytes &was, Bytes now) { steam::put_crc(g_rules, now); return steam::goes_on(g_rules, was, now); };
    Bytes was = at(2), now = was;
    set32(now, 0xFC, 200), more(now);
    check(says(was, now) == Past::yes && says(now, was) == Past::no, "a save played on, and not backwards");
    check(says(was, at(60)) == Past::no, "another game contradicts it");
    // a finished game contradicts nothing, and is no proof
    now = at(60), finish(now);
    check(says(was, now) == Past::maybe, "a finished game of somebody else can be anything played on: that is no proof");
    now = was, finish(now), std::memcpy(now.data() + kPeople, was.data() + kPeople, 12);
    check(says(was, now) == Past::yes, "a finished game that has this one's accidents is");
    // the least of a past
    Bytes young = was;
    for (const std::uint32_t battles : {29u, 30u}) set32(young, kBattles, battles), now = young, set32(now, 0xFC, 200), check(says(young, now) == (battles < 30 ? Past::maybe : Past::yes), "29 battles are too few to tell, 30 are not");
    // the numbers alone: two that are the same, or it could be one accident
    const auto numbers = [&](int same) {
        Bytes x = was, y = was;
        set32(x, kPeople, 90), set32(x, kPeople + 4, 1u << 29), set32(x, kPeople + 8, 1u << 29), set32(x, kPeople + 0x40, 7), y = x;
        for (int i = 0; i < 20; ++i) y[kGear + static_cast<std::size_t>(i) * 8 + 2] = 0;
        set32(y, kPeople, 91), set32(y, kPeople + 8, (1u << 29) + (same < 2)), set32(y, 0xFC, 200);
        return says(x, y);
    };
    check(numbers(2) == Past::yes && numbers(1) == Past::maybe, "one number that is the same is not enough, however large");
    // who hardly fought has the numbers of every game
    Bytes a = was, b;
    set32(a, kPeople, 7), set32(a, kPeople + 0x40, 7), b = a;
    for (int i = 0; i < 20; ++i) b[kGear + static_cast<std::size_t>(i) * 8 + 2] = 0;
    set32(b, 0xFC, 200);
    check(says(a, b) == Past::maybe, "the numbers of characters who hardly fought say nothing");
    // the equipment alone: fourteen pieces in the same place
    const auto pieces = [&](int same, auto change) {
        Bytes x = was, y;
        for (std::uint32_t i = 0; i < 20; ++i) x[kGear + i * 8 + 2] = 1;
        set32(x, kPeople, 7), set32(x, kPeople + 0x40, 7), y = x, set32(y, 0xFC, 200);
        for (std::uint32_t i = 3 + static_cast<std::uint32_t>(same); i < 20; ++i) y[kGear + i * 8 + 5] ^= 1;
        change(x, y);
        return says(x, y);
    };
    const auto none = [](Bytes &, Bytes &) {};
    check(pieces(14, none) == Past::yes && pieces(13, none) == Past::maybe, "fourteen pieces of equipment in the same place tell a game, thirteen do not");
    check(pieces(14, [](Bytes &, Bytes &y) { y[kGear + 5 * 8 + 3] = 9; }) == Past::yes, "who wears a piece does not matter");
    check(pieces(14, [](Bytes &x, Bytes &y) { x[kGear + 5 * 8 + 2] = y[kGear + 5 * 8 + 2] = 0; }) == Past::maybe, "a piece that was sold does not count");
    check(pieces(11, none) == Past::maybe, "what every game begins with does not count");
    now = was, set32(now, 0xFC, 200), now[kName] ^= 1;
    check(!steam::one_game(g_rules, was, now) && steam::one_game(g_rules, was, was), "another name of the first character is another game");
    check(says(was, now) == Past::no, "and that alone is enough to know it");
}

// Under the number of a save that came to the card there is another game now
void test_other_games() {
    // the same number, the card's save untouched, and more time played: the numbers alone said "played on"
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 2, 100)};
    in(card, files);
    steam::File other = made(1, 60, 5000, 1, kWhen + 100);
    steam::Report r = in(card, {other});
    check(r.added == 1 && !r.updated && r.kept_both == 1 && Seen(card).all.size() == 2 && Seen(card).of("BETEST-00001AB0100")->data[0x300] == files[0].data[0x300], "another game with more time does not take the place of a save");
    card = new_card(), in(card, files);
    r = in(card, {other}, true);
    check(r.added == 1 && !r.updated && Seen(card).all.size() == 2, "nor when the newest is asked for: they are not two of one game");
    for (const std::time_t when : {kWhen + 200, kWhen + 50}) {  // the other way, and the card's save the newer one and the older one
        card = new_card(), in(card, files), play(card, "BETEST-00001AB0100", 150, 0x44, when);
        std::vector<steam::File> there = {other};
        r = out(card, there, true);
        check(r.added == 1 && !r.updated && !r.older && there.size() == 2 && there[0].data == other.data, "nor does it go over another game's file, or stay out because of it");
    }

    // each thing that cannot be in the same game, alone
    const auto stays = [&](const char *what, auto change) {
        Bytes c = new_card();
        steam::File f = made(1, 2, 100);
        in(c, {f}), go_on(f, 200, 0x43, kWhen + 10);
        Bytes good = c;
        check(in(good, {f}).updated == 1, std::string("(played on, before ") + what + ")");
        change(f.data), steam::put_crc(g_rules, f.data);
        const steam::Report said = in(c, {f});
        check(said.added == 1 && !said.updated && Seen(c).all.size() == 2, std::string("both are kept: ") + what);
    };
    stays("less time", [](Bytes &b) { set32(b, 0xFC, 99); });
    stays("fewer battles", [](Bytes &b) { set32(b, kBattles, 201); });
    stays("a lower number in a row of them", [](Bytes &b) { --b[0x490]; });
    stays("a character with less", [](Bytes &b) { set32(b, kPeople + 0x48, 5); });
    stays("something seen that is not any more", [](Bytes &b) { for (std::uint32_t i = 31;; --i) if (b[kSeen + i]) { b[kSeen + i] = 0; break; } });
    stays("the same in a row of single bytes", [](Bytes &b) { for (std::uint32_t i = 15;; --i) if (b[0x4C1 + i * 2]) { b[0x4C1 + i * 2] = 0; break; } });
    stays("another name of the first character", [](Bytes &b) { b[kName] ^= 1; });

    // a finished game, of somebody else: it has everything, and is not this one played on. Both ways
    card = new_card(), files = {made(1, 2, 100)}, in(card, files);
    other = made(1, 60, 100, 1, kWhen + 100), finish(other.data);
    r = in(card, {other});
    check(r.added == 1 && !r.updated && r.kept_both == 1 && Seen(card).of("BETEST-00001AB0100")->data[0x300] == files[0].data[0x300], "a finished game does not take the place of an early save of another");
    card = new_card(), in(card, files);
    {
        CardFiles c;
        c.open_card(card.data(), card.size());
        Bytes b = other.data;
        b.resize(0x800), b[4] = 0, steam::put_crc(g_rules, b), c.write(c.folder("BETEST-00001AB0100"), "BETEST-00001AB0100", b, steam::date_of(kWhen + 100));
    }
    std::vector<steam::File> steams = files;
    r = out(card, steams);
    check(r.added == 1 && !r.updated && steams[0].data == files[0].data, "nor the other way");
    // the newest of two is asked for, but the first character has another name
    card = new_card(), in(card, files), play(card, "BETEST-00001AB0100", 150, 0x44, kWhen + 10);
    other = files[0], go_on(other, 160, 0x43, kWhen + 20), other.data[kName] ^= 1, steam::put_crc(g_rules, other.data);
    check(in(card, {other}, true).added == 1, "another name is never the newest of the same game");
    // Steam's file was played on since the export: the card's save does not go over it
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), play(card, "BETEST-00001AB0100", 300, 0x45, kWhen + 30), play(card, "BETEST-00001AB0100", 310, 0x45, kWhen + 31);
    steams = files, go_on(steams[0], 200, 0x46, kWhen + 20);
    const Bytes on = steams[0].data;
    r = out(card, steams);
    check(r.added == 1 && !r.updated && r.kept_both == 1 && steams[0].data == on, "a file that was played on in Steam is not written over, even by a save that has all of it");
    files = {made(1, 2, 100)};

    // hardly begun: nothing tells it from another game yet, so both are kept even when it is the same one
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 28), steam::put_crc(g_rules, files[0].data);
    in(card, files), go_on(files[0], 200, 0x43, kWhen + 10);
    check(in(card, files).added == 1 && Seen(card).all.size() == 2, "a save from a game's first hours is not written over");

    // the same numbers in another folder: another PC, another player
    card = new_card(), files = {made(1, 2, 100)}, in(card, files);
    std::vector<steam::File> there = files;
    go_on(there[0], 300, 0x44, kWhen + 20);
    r = in(card, there, false, kThere);
    check(r.added == 1 && !r.updated && Seen(card).all.size() == 2, "the same number in another folder is another file");
    there = {made(1, 61, 100)};
    std::vector<int> numbers;
    play(card, "BETEST-00001AB0100", 150, 0x45, kWhen + 30);
    r = out(card, there, false, &numbers, kThere);
    check(r.added == 2 && !r.updated && there[0].data == made(1, 61, 100).data && std::find(numbers.begin(), numbers.end(), 1) == numbers.end(), "and nothing goes over it");

    // ... not even the newest of one game: which file is this save's is only known in the folder it came from
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), there = files;
    go_on(there[0], 120, 0x47, kWhen + 5), play(card, "BETEST-00001AB0100", 150, 0x45, kWhen + 30);
    const Bytes theirs = there[0].data;
    std::vector<steam::File> here = there;
    check(out(card, here, true).updated == 1, "(in its own folder the newest takes the place)");
    card = new_card(), in(card, files), play(card, "BETEST-00001AB0100", 150, 0x45, kWhen + 30);
    r = out(card, there, true, nullptr, kThere);
    check(r.added == 1 && !r.updated && there[0].data == theirs, "in another folder it does not");

    // a look into another folder that has the same save does not take it away from its own
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), there = files, there[0].number = 5;
    check(in(card, there, false, kThere).same == 1 && out(card, there, false, nullptr, kThere).same == 1, "(the same save in another folder)");
    play(card, "BETEST-00001AB0100", 150, 0x45, kWhen + 30);
    check(out(card, files).updated == 1 && files.size() == 1, "a save still goes to its own file after a look into another folder");

    // the other way: Steam's file is another game with less time than the card's save by now
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), play(card, "BETEST-00001AB0100", 9000, 0x46, kWhen + 40);
    there = {made(1, 62, 50)};
    r = out(card, there);
    check(r.added == 1 && !r.updated && r.kept_both == 1 && there[0].data == made(1, 62, 50).data && there.size() == 2, "a save does not go over another game's file");
    // ... and even when it is still the file it was, what is on the card must be that game: here another one was saved over it
    card = new_card(), files = {made(1, 2, 100)}, in(card, files);
    {
        CardFiles c;
        c.open_card(card.data(), card.size());
        Bytes b = made(1, 63, 7000).data;
        b.resize(0x800), b[4] = 0, steam::put_crc(g_rules, b), c.write(c.folder("BETEST-00001AB0100"), "BETEST-00001AB0100", b, steam::date_of(kWhen + 50));
    }
    there = files, r = out(card, there);
    check(r.added == 1 && !r.updated && there[0].data == files[0].data, "a longer game saved over an old one on the card gets a file of its own");

    // "already there" only when it is
    card = new_card(), files = {made(1, 2, 100)}, in(card, files);
    there = {made(1, 64, 5000)};
    r = out(card, there);
    check(!r.same && r.added == 1 && there.size() == 2 && there[1].data == files[0].data, "Steam's file is another game now: the card's save goes back, to a free number");
    there = files, there[0].data[kState] ^= 1, there[0].wrong = steam::wrong_with(g_rules, there[0].data, true);
    r = out(card, there);
    check(!r.same && r.added == 1 && there.size() == 2 && there[1].data == files[0].data, "Steam's file is damaged: the card's good one goes back");
}

void test_two_folders() {  // two PCs in turn: one save, one file in each
    Bytes card = new_card();
    std::vector<steam::File> pc = {made(1, 2, 100)}, deck;
    in(card, pc);
    std::uint32_t time = 100;
    for (int turn = 0; turn < 5; ++turn) {
        time += 10, play(card, "BETEST-00001AB0100", time, static_cast<std::uint8_t>(turn), kWhen + time), out(card, pc);
        time += 10, play(card, "BETEST-00001AB0100", time, static_cast<std::uint8_t>(turn), kWhen + time), out(card, deck, false, nullptr, kThere);
        check(pc.size() == 1 && deck.size() == 1 && Seen(card).all.size() == 1, "after turn " + std::to_string(turn) + " each folder has one file of the save");
    }
    time += 10, go_on(deck[0], time, 0x33, kWhen + time);
    check(in(card, deck, false, kThere).updated == 1 && out(card, pc).updated == 1 && Seen(card).all.size() == 1 && pc[0].data[kState] == 0x33, "played on on the other one, it comes to the card and to the PC");
}

// The copies that are kept while nobody can tell, and how they go
void test_tidy() {
    int on_card = 0, in_steam = 0;
    std::vector<int> removed;
    const auto tidy = [&](Bytes &card, std::vector<steam::File> &files, bool count, int refuse = -1) {
        on_card = in_steam = 0, removed.clear();
        steam::Report r;
        check(steam::tidy(g_rules, saves::all(), card, kHere, files, count ? std::function<std::string(const steam::File &)>() : [&](const steam::File &f) { return f.number == refuse ? std::string("it is refused") : (removed.push_back(f.number), std::string()); }, r) && whole(card), "tidying leaves a whole card");
        for (const std::string &copy : r.copies) ++(copy.rfind("card ", 0) == 0 ? on_card : in_steam);
        for (const int n : removed) std::erase_if(files, [&](const steam::File &f) { return f.number == n; });
        return r;
    };
    // an early save, played on in Steam five times, imported each time
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 2, 100)};
    set32(files[0].data, kBattles, 9), steam::put_crc(g_rules, files[0].data), in(card, files);
    for (int i = 1; i <= 5; ++i) go_on(files[0], 100 + static_cast<std::uint32_t>(i) * 10, static_cast<std::uint8_t>(i), kWhen + i), in(card, files);
    check(Seen(card).all.size() == 6, "five times nobody can tell: six saves");
    Bytes was = card;
    tidy(card, files, true);
    check(on_card == 5 && in_steam == 0 && card == was, "five older copies are counted, nothing is touched");
    // one of them was played on on the card, another one is a different game's by now: those are nobody's copies
    Bytes kept = card;
    play(kept, "BETEST-00001AB0101", 115, 0x55, kWhen + 50);  // (a little: the later saves could still have gone on from it)
    tidy(kept, files, true);
    check(on_card == 4, "a copy that was played on is not one any more");
    tidy(card, files, false);
    Seen s(card);
    check(on_card == 5 && s.all.size() == 1 && s.all[0].data[kState] == 5 && removed.empty(), "they go, and the last one stays");
    check(in(card, files).same == 1 && !in(card, files).moved(), "which is still Steam's file");
    in(card, {made(2, 3, 100), made(3, 4, 100)});
    check(Seen(card).all.size() == 3, "the places are free again");
    // another game came under the number: the old save is not a copy of it
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), in(card, {made(1, 60, 5000, 1, kWhen + 5)});
    files = {made(1, 60, 5000, 1, kWhen + 5)}, tidy(card, files, false);
    check(on_card == 0 && Seen(card).all.size() == 2, "a save of another game is not a copy");
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), go_on(files[0], 200, 0x5A, kWhen + 5), files[0].data[kName] ^= 1, steam::put_crc(g_rules, files[0].data), in(card, files);
    tidy(card, files, false);
    check(on_card == 0 && Seen(card).all.size() == 2, "nor when only the first character's name tells them apart");
    // the save of a game with 33 battles, then somebody else's finished game from the same place: nothing speaks against it, and that is no proof
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 33), steam::put_crc(g_rules, files[0].data), in(card, files);
    files[0] = made(1, 60, 5000, 1, kWhen + 5), finish(files[0].data), in(card, files);
    check(Seen(card).all.size() == 2 && steam::goes_on(g_rules, Seen(card).of("BETEST-00001AB0100")->data, files[0].data) == steam::Past::maybe, "(both are kept)");
    was = card, tidy(card, files, false);
    check(on_card == 0 && in_steam == 0 && card == was, "a finished game of somebody else makes no older copy of a save");
    // the other way: a save of the card's was exported, then somebody else's finished game was saved over it
    const auto over = [](Bytes &image, Bytes b, std::time_t when) {
        CardFiles c;
        c.open_card(image.data(), image.size()), b.resize(0x800), b[4] = 0, steam::put_crc(g_rules, b);
        c.write(c.folder("BETEST-00001AB0100"), "BETEST-00001AB0100", b, steam::date_of(when));
    };
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 9), steam::put_crc(g_rules, files[0].data), in(card, files), play(card, "BETEST-00001AB0100", 110, 1, kWhen + 1), out(card, files);
    Bytes somebody = made(1, 60, 5000).data;
    finish(somebody), over(card, somebody, kWhen + 9), out(card, files);
    check(files.size() == 3 && steam::goes_on(g_rules, files[1].data, files[2].data) == steam::Past::maybe, "(three files: the first, the one played on, somebody else's)");
    tidy(card, files, false);
    check(on_card == 0 && in_steam == 0 && files.size() == 3, "nor does it make one of a file that was exported");
    // nearly the same: 40 bytes may differ, and the time and the names do not count
    for (const int differ : {40, 41}) {
        const Bytes before = made(1, 2, 100).data;
        Bytes after = before;
        for (int i = 0; i < differ; ++i) after[0x700 + static_cast<std::size_t>(i)] ^= 1;
        set32(after, 0xFC, 0x01020304), after[kName + 45] ^= 1;
        set32(after, kPeople, 91 + 2), set32(after, kPeople + 4, 9001 + 2 * 977), set32(after, kPeople + 8, 301 + 2 * 7), set32(after, kPeople + 0x40, 91 + 2), set32(after, kPeople + 0x44, 9001 + 2 * 977), set32(after, kPeople + 0x48, 301 + 2 * 7);
        for (int i = 0; i < 6; ++i) after[0x700 + static_cast<std::size_t>(i)] ^= 1;   // (those six numbers differ in a byte each)
        steam::put_crc(g_rules, after);
        check(steam::goes_on(g_rules, before, after) == steam::Past::maybe && steam::older_state(g_rules, before, after) == (differ == 40) && !steam::older_state(g_rules, after, before), std::to_string(differ) + " bytes that differ");
    }
    // the way to Steam: the card's early save, played on and exported five times
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 9), steam::put_crc(g_rules, files[0].data), in(card, files);
    const Bytes first = files[0].data;
    for (int i = 1; i <= 5; ++i) play(card, "BETEST-00001AB0100", 100 + static_cast<std::uint32_t>(i) * 10, static_cast<std::uint8_t>(i), kWhen + i), out(card, files);
    check(files.size() == 6, "five times nobody can tell: six files");
    std::vector<steam::File> other = files;
    was = card;
    go_on(other[2], other[2].data[0x10] + 1u, 0x66, kWhen + 90), tidy(card, other, true);  // (a little, here too)
    check(in_steam == 3, "a file that Steam wrote since is no copy");
    steam::Report r = tidy(card, files, false, 4);
    check(in_steam == 3 && r.failed == 1 && files.size() == 3, "a file that cannot be removed is said, the others go");
    r = tidy(card, files, false);
    check(in_steam == 1 && files.size() == 2 && files[0].data == first && files[1].data[kState] == 5, "what stays: the file the Steam version wrote, and the last one");
    check(on_card == 0 && Seen(card).all.size() == 1, "and the save on the card");
    // imported, and exported before the copies went: each copy has a file of its own by now, and goes with it
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 9), steam::put_crc(g_rules, files[0].data), in(card, files);
    for (int i = 1; i <= 3; ++i) go_on(files[0], 100 + static_cast<std::uint32_t>(i) * 10, static_cast<std::uint8_t>(i), kWhen + i), in(card, files), out(card, files);
    check(Seen(card).all.size() == 4 && files.size() == 4, "three copies on each side");
    kept = card, other = files, was = card;
    tidy(card, files, true);
    check(on_card == 3 && in_steam == 3 && card == was && files.size() == 4, "they are counted on both sides");
    tidy(card, files, false);
    check(on_card == 3 && in_steam == 3 && files.size() == 1 && files[0].data[kState] == 3 && Seen(card).all.size() == 1 && Seen(card).all[0].data[kState] == 3, "and go on both, the last one stays");
    check(!in(card, files).moved() && !out(card, files).moved(), "after that nothing is new on either side");
    card = kept, files = other, go_on(files[1], files[1].data[0x10] + 1u, 0x66, kWhen + 90), tidy(card, files, false);
    check(on_card == 2 && in_steam == 2 && files.size() == 2 && Seen(card).all.size() == 2, "one whose own file was played on in Steam stays, and its file");
    card = kept, files = other, play(card, "BETEST-00001AB0101", 115, 0x55, kWhen + 50), tidy(card, files, false);
    check(on_card == 2 && in_steam == 2 && files.size() == 2 && Seen(card).all.size() == 2, "one that was played on on the card stays, and its file");
    card = kept, files = other, tidy(card, files, false, 4);
    check(on_card == 2 && in_steam == 2 && files.size() == 2 && Seen(card).all.size() == 2, "one whose file cannot be removed stays on the card too");
    // and the other way: exported, and imported before the copies went
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 9), steam::put_crc(g_rules, files[0].data), in(card, files);
    for (int i = 1; i <= 3; ++i) play(card, "BETEST-00001AB0100", 100 + static_cast<std::uint32_t>(i) * 10, static_cast<std::uint8_t>(i), kWhen + i), out(card, files), in(card, files);
    check(Seen(card).all.size() == 4 && files.size() == 4, "three copies on each side, the other way");
    kept = card, other = files, tidy(card, files, false);
    check(on_card == 2 && in_steam == 2 && files.size() == 2 && files[0].data[kState] == made(1, 2, 100).data[kState] && Seen(card).of("BETEST-00001AB0100")->data[kState] == 3 && Seen(card).all.size() == 2, "what an export wrote goes on both sides; the file the Steam version wrote stays, and what came from it");
    card = kept, files = other;
    for (const steam::CardSave &x : Seen(kept).all) if (x.data[kState] == 1) play(card, x.name, x.data[0x10] + 1u, 0x55, kWhen + 50);
    tidy(card, files, false);
    check(on_card == 1 && in_steam == 1 && files.size() == 3 && Seen(card).all.size() == 3, "one that came back and was played on stays, and its file");
    // the player has the same save on the card a second time (saved into two places): the file is that one's too, and stays with it
    card = new_card(), files = {made(1, 2, 100)}, set32(files[0].data, kBattles, 9), steam::put_crc(g_rules, files[0].data), in(card, files);
    play(card, "BETEST-00001AB0100", 110, 1, kWhen + 1), out(card, files);
    {
        CardFiles c;
        c.open_card(card.data(), card.size());
        Bytes b;
        c.read(c.folder("BETEST-00001AB0100"), "BETEST-00001AB0100", b);
        c.write(c.make_folder("BETEST-00001AB0105", steam::date_of(kWhen + 1)), "BETEST-00001AB0105", b, steam::date_of(kWhen + 1));
    }
    play(card, "BETEST-00001AB0100", 120, 2, kWhen + 2), out(card, files);
    check(files.size() == 3 && Seen(card).all.size() == 2, "(two saves here, three files there)");
    tidy(card, files, false);
    check(on_card == 0 && in_steam == 0 && files.size() == 3 && Seen(card).all.size() == 2, "a file that is the file of another save of the player's stays, and the save");
    // a save the player made here and took there: not a copy, whatever became of it there
    card = new_card(), files.clear();
    {
        CardFiles c;
        c.open_card(card.data(), card.size());
        Bytes b = made(1, 9, 100).data;
        b.resize(0x800), b[4] = 0, set32(b, kBattles, 9), steam::put_crc(g_rules, b);
        c.write(c.make_folder("BETEST-00001AB0100", steam::date_of(kWhen)), "BETEST-00001AB0100", b, steam::date_of(kWhen));
    }
    out(card, files), go_on(files[0], 200, 0x77, kWhen + 9), in(card, files), tidy(card, files, true);
    check(Seen(card).all.size() == 2 && on_card == 0 && in_steam == 0, "a save the player made on the card is never a copy");
}

// One wrong bit in a page: a console puts it right when it reads the page, and so does this before it reads or writes anything
void test_bits() {
    Bytes card = new_card();
    in(card, {made(1, 2, 100), made(2, 3, 100), made(3, 4, 100)});
    const Bytes good = card;
    std::vector<std::size_t> pages;
    for (std::size_t p = 0; p < 16384; ++p) if (card[p * 528 + 527] != 0xFF) pages.push_back(p);
    unsigned seed = 7;
    const auto next = [&] { return seed = seed * 1103515245u + 12345u, seed >> 8; };
    bool all = true, passes = true;
    for (int i = 0; i < 4000; ++i) {
        const std::size_t at = pages[next() % pages.size()] * 528 + next() % 524;   // (its 512 bytes, and the 12 of the ECC)
        const unsigned bit = next() % 8;
        if (at % 528 >= 512 && (at % 528 - 512) % 3 == 0 && bit % 4 == 3) continue;   // (two bits of the ECC that mean nothing: a card with one of them on is damaged)
        card[at] ^= static_cast<std::uint8_t>(1u << bit);
        passes = passes && (at < 528 || whole(card)), all = all && ps2::iop::sio2::repair_card(card.data() + at / 528 * 528, 528) == 1 && std::equal(card.begin() + static_cast<std::ptrdiff_t>(at / 528 * 528), card.begin() + static_cast<std::ptrdiff_t>(at / 528 * 528 + 528), good.begin() + static_cast<std::ptrdiff_t>(at / 528 * 528));
        card = good;
    }
    check(all && passes, "every single wrong bit is put right, in a page and in its ECC");
    check(ps2::iop::sio2::repair_card(card.data(), card.size()) == 0 && card == good, "a card with none stays as it is");
    // tables that point nowhere: refused, not followed
    for (const std::size_t at : {std::size_t{52}, std::size_t{56}, std::size_t{60}, std::size_t{61}, std::size_t{62}, std::size_t{63}, std::size_t{80}, std::size_t{83}, std::size_t{82 * 528 + 4}, std::size_t{82 * 528 + 5}})
        for (int bit = 0; bit < 8; ++bit) {
            card = good, card[at] ^= static_cast<std::uint8_t>(1 << bit), ps2::iop::sio2::page_ecc(card.data() + at / 528 * 528, card.data() + at / 528 * 528 + 512);
            steam::Report r;
            steam::import(g_rules, saves::all(), card, kHere, {made(5, 5, 100)}, false, r);
        }
    check(true, "80 cards whose tables point somewhere else");
}

void test_newest() {  // the newest is the one saved last, whichever side was left alone
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 2, 1000)};
    in(card, files);
    steam::File old = made(1, 2, 900, 1, kWhen - 90000);
    steam::Report r = in(card, {old}, true);
    check(r.older == 1 && !r.moved() && Seen(card).of("BETEST-00001AB0100")->data[0x300] == files[0].data[0x300] && saves::u32(Seen(card).of("BETEST-00001AB0100")->data.data() + 0x10) == 1000, "an older file does not take the place of a save nobody played on");
    Bytes both = card;
    check(in(both, {old}).added == 1, "(without asking for the newest both are kept)");
    old.changed = kWhen;
    check(in(card, {old}, true).added == 1, "of the same moment: both");
}

void test_links() {
    // a save whose 16-bit check came out the same after playing on is not "as it came"
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 2, 100)};
    in(card, files);
    Bytes b = Seen(card).all.at(0).data;
    const std::uint32_t want = steam::crc_in(g_rules, b);
    more(b), set32(b, 0x10, 150), set32(b, 0xFC, 150);
    for (std::uint32_t i = 0; i < 1000000 && (i == 0 || steam::crc_in(g_rules, b) != want); ++i) set32(b, 0x7F0, i * 2654435761u), steam::put_crc(g_rules, b);
    check(steam::crc_in(g_rules, b) == want, "(two saves with one check)");
    {
        CardFiles c;
        c.open_card(card.data(), card.size()), c.write(c.folder("BETEST-00001AB0100"), "BETEST-00001AB0100", b, steam::date_of(kWhen + 5));
    }
    Bytes copy = card;
    std::vector<steam::File> there = files;
    check(out(copy, there).updated == 1, "it goes to its file");
    there = files, go_on(there[0], 160, 0x47, kWhen + 9);
    steam::Report r = in(card, there);
    check(r.added == 1 && !r.updated, "and is not written over");
    check(saves::sha256(reinterpret_cast<const std::uint8_t *>("abc"), 3)[0] == 0xBA && saves::sha256(reinterpret_cast<const std::uint8_t *>("abc"), 3)[31] == 0xAD && saves::sha256(nullptr, 0)[0] == 0xE3, "SHA-256, by the standard's examples");

    // an export that wrote its files and never got to the card: the next one sets the links right
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), play(card, "BETEST-00001AB0100", 150, 0x48, kWhen + 10);
    copy = card, there = files, out(copy, there);
    r = out(card, there);
    check(r.same == 1 && !r.moved(), "all there already");
    go_on(there[0], 200, 0x49, kWhen + 20);
    r = in(card, there);
    check(r.updated == 1 && !r.added && Seen(card).all.size() == 1, "and the save goes on as one");
    // the same, and it is an import that comes next
    card = new_card(), files = {made(1, 2, 100)}, in(card, files), play(card, "BETEST-00001AB0100", 150, 0x48, kWhen + 10);
    copy = card, there = files, out(copy, there);
    r = in(card, there);
    check(r.same == 1 && !r.moved(), "all here already");
    go_on(there[0], 200, 0x49, kWhen + 20);
    r = in(card, there);
    check(r.updated == 1 && !r.added && Seen(card).all.size() == 1, "and after an import too it goes on as one");
    // one file that cannot be written: the others are, with their links
    card = new_card(), files = {made(1, 2, 100), made(2, 3, 100), made(3, 4, 100)}, in(card, files);
    for (const char *name : {"BETEST-00001AB0100", "BETEST-00001AB0101", "BETEST-00001AB0102"}) play(card, name, 150, 0x4A, kWhen + 10);
    there = files, r = out(card, there, false, nullptr, kHere, 2);
    check(r.failed == 1 && r.updated == 2 && there[1].data == files[1].data && there[2].data[kState] == 0x4A, "one file cannot be written: the rest is");
    r = out(card, there);
    check(r.updated == 1 && r.same == 2 && there[1].data[kState] == 0x4A, "and that one the next time");
    // a file that is there and cannot be read just now: nobody knows what is in it, so its save is not written a second time
    card = new_card(), files = {made(1, 2, 100), made(2, 3, 100)}, in(card, files);
    play(card, "BETEST-00001AB0101", 150, 0x4B, kWhen + 10), there = files, there[0].unread = true, there[0].wrong = "it cannot be read", there[0].data.clear();
    copy = card, r = out(copy, there);
    check(r.updated == 1 && !r.added && !r.failed && !r.damaged && there.size() == 2 && r.unread == std::vector<std::string>{"sav_001"}, "a file that cannot be read is named, and nothing is written for it");
    copy = card, r = in(copy, there);
    check(!r.moved() && !r.damaged && r.unread == std::vector<std::string>{"sav_001"}, "nor does an import call it damaged");
    // Steam has the same save twice: the card is not written anew for it every time
    card = new_card(), files = {made(1, 2, 100), made(2, 2, 100)}, in(card, files);
    copy = card;
    check(in(card, files).same == 2 && card == copy, "the same save twice: nothing to do is nothing done");
}

void test_room() {  // an update needs no more room than there is
    Bytes card = new_card();
    std::vector<steam::File> files = {made(1, 2, 100)};
    in(card, files);
    const auto fill = [](Bytes &c, std::uint32_t leave) {
        CardFiles k;
        k.open_card(c.data(), c.size());
        const std::uint32_t free = k.free_clusters() - k.room_for_new(0, 0) + (k.room_for_new(0, 0) - 1);
        k.write(k.make_folder("BIG", steam::date_of(kWhen)), "BIG", Bytes((free - 2 - leave) * 1024), steam::date_of(kWhen));
        return k.free_clusters();
    };
    Bytes full = card;
    const std::uint32_t left = fill(full, 0);
    go_on(files[0], 200, 0x43, kWhen + 10);
    check(left <= 1 && in(full, files).updated == 1, "on a full card a save is still brought up to date");
    // a new save: with every number of free clusters it fits exactly or is refused, never half written
    bool good = true, fitted = false, refused = false;
    for (std::uint32_t leave = 0; leave < 14; ++leave)
        for (int odd = 0; odd < 2; ++odd) {
            Bytes c = new_card();
            if (odd) in(c, {made(5, 9, 100)});
            fill(c, leave);
            const Bytes was = c;
            const steam::Report r = in(c, {made(1, 1, 100)});
            good = good && (r.added == 1 ? r.full == 0 : r.full == 1 && c == was), fitted |= r.added == 1, refused |= r.full == 1;
        }
    check(good && fitted && refused, "a new save fits exactly or is refused");
}

int command(const std::vector<std::string> &words) {  // -1: not a command line of this
    std::vector<std::string> text = {"ps2run"};
    text.insert(text.end(), words.begin(), words.end());
    std::vector<char *> argv;
    for (std::string &w : text) argv.push_back(w.data());
    int code = 0;
    return ps2::steam::command_line(static_cast<int>(argv.size()), argv.data(), code) ? code : -1;
}
void lists(const fs::path &home, const std::string &names = kNames) {
    write_file(home / "steam.txt", std::string(kSteam)), write_file(home / "names.txt", names);
    ps2::os::set_env("PS2_STEAM_SAVES", ps2::os::utf8(home / "steam.txt")), ps2::os::set_env("PS2_SAVE_NAMES", ps2::os::utf8(home / "names.txt"));
    check(saves::read_list(ps2::os::utf8(home / "names.txt"), "").empty(), "(the names)");
}
void test_folders() {  // which folders are Steam's, cards that are none, and the command line
    const fs::path home = g_work / "steam-test-folders";
    fs::remove_all(home);
    for (const char *name : {"Documents", "MAKER/THE GAME & CO/ONE", "MAKER/THE GAME & CO/ONE-2", "loose"}) fs::create_directories(home / name);
    lists(home);
    write_file(home / "loose/sav_004", made(4, 4, 100).data), write_file(home / "MAKER/THE GAME & CO/ONE-2/sav2_001", Bytes(10, 0));
    const std::string card = ps2::os::utf8(home / "card.ps2"), loose = ps2::os::utf8(home / "loose");
    const auto find = [&](const char *name) { return command({"--steam-find", "--steam-folder", ps2::os::utf8(home / name)}); };
    check(find("Documents") == 1 && find("MAKER/THE GAME & CO/ONE-2") == 1 && find("nowhere") == 1 && find("steam.txt") == 1, "an empty folder, the other game's, none and a file are not Steam's");
    check(find("") == 0 && find("MAKER") == 0 && find("MAKER/THE GAME & CO/ONE") == 0 && find("MAKER/THE GAME & CO/ONE/") == 0 && find("loose") == 0, "its own by its name, from above it too, and one with its saves in it");
    check(command({"--steam-export", "--memcard", card, "--steam-folder", ps2::os::utf8(home / "Documents")}) == 1 && fs::is_empty(home / "Documents") && !fs::exists(card), "nothing goes into a folder that is not");
    check(command({"--steam-import", "--memcard", card, "--steam-folder", ""}) == 1 && command({"--steam-import", "--memcard", card, "--steam-folder"}) == 1 && command({"--steam-import", "--steam-folder", loose}) == 1 &&
              command({"--steam-import", "--memcard", card, "--steam-folder", loose, "--newer"}) == 1 && !fs::exists(card), "a value that is missing and a word nobody knows are refused");
    check(command({"--disc", "x"}) == -1 && command({"--disc", "x", "--steam-import"}) == -1 && command({}) == -1, "another command line is left alone");

    // a card file that is none, or damaged: left as it is, and no other card is filled in its place
    Bytes bad = new_card();
    bad[100 * 528 / 100] ^= 0x55, bad[1] ^= 0xFF;
    for (const Bytes &b : {Bytes(1000, 7), bad}) {
        write_file(home / "card.ps2", b);
        fs::create_directories(home / "card.backups"), write_file(home / "card.backups/card_2026-01-01_00-00-00.ps2", new_card());
        check(ps2::steam::exchange(ps2::steam::Way::import, {card, loose}).why == ps2::steam::Result::Why::bad_card && command({"--steam-import", "--memcard", card, "--steam-folder", loose}) == 1, "a card that cannot be used is said");
        fs::remove(home / "card.ps2.lock");
        std::size_t files = 0;
        for (const auto &e : fs::directory_iterator(home)) files += ps2::os::utf8(e.path().filename()).rfind("card", 0) == 0;
        check(read_file(home / "card.ps2") == b && files == 2, "and left as it is, with nothing beside it");
    }
    fs::remove_all(home);
}

void test_files() {  // the whole way, with a folder and a card file
    const fs::path home = g_work / "steam-test", dir = home / "maker/The Game & Co/One";  // (capitals as someone else wrote them)
    fs::remove_all(home);
    fs::create_directories(dir);
    std::string names = kNames;
    names.replace(names.find("slots 9"), 7, "slots 30");
    lists(home, names);
    using ps2::steam::Way;
    ps2::steam::Options o;
    o.card = ps2::os::utf8(home / "card.ps2"), o.folder = ps2::os::utf8(home / "nowhere");
    using Why = ps2::steam::Result::Why;
    check(ps2::steam::exchange(Way::import, o).why == Why::wrong_folder && !fs::exists(home / "card.ps2"), "a folder that is not there is said, and nothing is made");
    o.folder = ps2::os::utf8(home);
    const steam::File one = made(1, 1, 100), two = made(2, 2, 200);
    write_file(dir / "sav_001", one.data), write_file(dir / "sav_002", two.data), write_file(dir / "sav_003", Bytes(100, 1)), write_file(dir / "other.txt", std::string("not a save"));
    ps2::steam::Result r = ps2::steam::exchange(Way::import, o);
    check(r.error.empty() && r.added == 2 && r.damaged == 1 && fs::equivalent(ps2::os::path(r.folder), dir), "its saves come; the folder is found below the chosen one");
    Bytes card = read_file(home / "card.ps2");
    check(whole(card) && Seen(card).of("BETEST-00001AB0100") && Seen(card).of("BETEST-00001AB0101"), "they are in the card's file, under the disc's own name");
    check(!fs::exists(home / "card.ps2.tmp") && r.backup.empty(), "there was no card before it: no copy");
    check(read_file(dir / "sav_001") == one.data && read_file(dir / "sav_003") == Bytes(100, 1), "Steam's files are as they were");
    r = ps2::steam::exchange(Way::export_, o);
    check(r.error.empty() && !r.added && !r.updated && r.same == 2 && r.backup.empty(), "nothing to export yet");
    const auto change = [&](const std::function<void(Bytes &)> &with) { Bytes c = read_file(home / "card.ps2"); with(c), write_file(home / "card.ps2", c); };   // (the game played, saved and was closed)
    const auto plays = [&](std::uint32_t time, std::uint8_t done, std::time_t when) { change([&](Bytes &c) { play(c, "BETEST-00001AB0101", time, done, when); }); };
    plays(300, 0x42, kWhen + 9);
    r = ps2::steam::exchange(Way::export_, o);
    const Bytes now = read_file(dir / "sav_002");
    check(r.error.empty() && r.updated == 1 && now.size() == 0xC00 && now[kState] == 0x42 && steam::wrong_with(g_rules, now, true).empty(), "a save played on goes to its file");
    check(!r.backup.empty() && read_file(ps2::os::path(r.backup) / "sav_002") == two.data && !fs::exists(ps2::os::path(r.backup) / "sav_001"), "what was there has a copy");
    check(!fs::exists(dir / "sav_002.tmp") && read_file(dir / "sav_003") == Bytes(100, 1) && read_file(dir / "other.txt").size() == 10, "and nothing else in the folder changed");
    const Bytes before = read_file(home / "card.ps2");
    r = ps2::steam::exchange(Way::export_, o);
    check(r.same == 2 && !r.updated && read_file(home / "card.ps2") == before, "once is enough");
    // no backup can be made (a file stands where its folder would be): nothing is written
    plays(400, 0x43, kWhen + 19);
    const Bytes card_then = read_file(home / "card.ps2"), two_then = read_file(dir / "sav_002");
    fs::rename(home / "card.steam-backups", home / "kept"), write_file(home / "card.steam-backups", Bytes(1, 0));
    r = ps2::steam::exchange(Way::export_, o);
    check(r.failed == 1 && !r.updated && read_file(dir / "sav_002") == two_then && read_file(home / "card.ps2") == card_then, "without a backup Steam's file is not written over");
    fs::remove(home / "card.steam-backups"), fs::rename(home / "card.backups", home / "kept2"), write_file(home / "card.backups", Bytes(1, 0));
    write_file(dir / "sav_004", made(4, 9, 100).data);
    r = ps2::steam::exchange(Way::import, o);
    check(!r.error.empty() && !r.added && !r.same && read_file(home / "card.ps2") == card_then, "nor the card, and nothing is said to have come");
    fs::remove(home / "card.backups"), fs::rename(home / "kept2", home / "card.backups"), write_file(home / "card.steam-backups", Bytes(1, 0));
    r = ps2::steam::exchange(Way::import, o);
    check(!r.error.empty() && read_file(home / "card.ps2") == card_then, "nor without the copy that is kept for good");
    fs::remove(home / "card.steam-backups");
    r = ps2::steam::exchange(Way::import, o);
    check(r.error.empty() && r.added == 1 && read_file(ps2::os::path(r.backup) / "card.ps2") == card_then, "the card from before an import is kept where nothing takes it away");

    // a file that cannot be written (a folder of that name): the others go on, and it is said
    const Bytes three = made(7, 30, 100).data;
    change([](Bytes &c) { in(c, {made(5, 31, 100), made(6, 32, 100), made(7, 30, 100)}, false, kThere); });
    fs::create_directories(dir / "sav_005.tmp");   // (the first free number: its new file cannot be made)
    r = ps2::steam::exchange(Way::export_, o);
    check(r.error.empty() && r.failed >= 1 && r.added == 0 + static_cast<int>(fs::exists(dir / "sav_006")) + static_cast<int>(fs::exists(dir / "sav_007")), "what cannot be written is counted, the rest is written");
    fs::remove(dir / "sav_005.tmp");
    r = ps2::steam::exchange(Way::export_, o);
    check(r.error.empty() && !r.failed, "and it goes when it can");
    r = ps2::steam::exchange(Way::export_, o);
    check(!r.added && !r.updated && !r.failed, "after which nothing is left to do");
    // the file's date is the save's
    plays(500, 0x51, kWhen + 4321);
    const auto everything = [&] {
        std::vector<std::pair<std::string, saves::Hash>> all;
        for (const auto &e : fs::recursive_directory_iterator(home)) if (e.is_regular_file() && e.path().extension() != ".lock") { const Bytes b = read_file(e.path()); all.emplace_back(ps2::os::utf8(e.path()), saves::sha256(b.data(), b.size())); }
        std::sort(all.begin(), all.end());
        return all;
    };
    write_file(dir / "sav_011", made(11, 70, 100).data);
    const auto since = [&](const fs::path &p) { return std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - fs::last_write_time(p)).count(); };
    r = ps2::steam::exchange(Way::export_, o);
    check(r.updated == 1 && std::abs(since(dir / "sav_002") - (std::time(nullptr) - (kWhen + 4321))) <= 1, "a file has the date of its save");
    // two exports in one second: two folders, each with what it wrote over
    std::vector<std::string> backups = {r.backup};
    for (int i = 0; i < 3; ++i) {
        const Bytes then = read_file(dir / "sav_002");
        plays(510 + static_cast<std::uint32_t>(i), 0x52, kWhen + 5000 + i);
        r = ps2::steam::exchange(Way::export_, o);
        check(r.updated == 1 && std::find(backups.begin(), backups.end(), r.backup) == backups.end() && read_file(ps2::os::path(r.backup) / "sav_002") == then, "each export has a folder of its own for what it wrote over");
        backups.push_back(r.backup);
    }
    // Steam's files are written, then the card cannot be: the export worked, and the next one sets the notes right
    plays(600, 0x53, kWhen + 6000);
    fs::rename(home / "card.backups", home / "kept3"), write_file(home / "card.backups", Bytes(1, 0));
    r = ps2::steam::exchange(Way::export_, o);
    check(r.error.empty() && r.updated == 1 && read_file(dir / "sav_002")[kState] == 0x53, "the files are written: that is no failure");
    fs::remove(home / "card.backups"), fs::rename(home / "kept3", home / "card.backups");
    check(ps2::steam::exchange(Way::export_, o).same >= 1, "the next one finds them there");
    // a file that could not be written over: nothing was, so no copy is spoken of
    plays(700, 0x54, kWhen + 7000);
    fs::create_directories(dir / "sav_002.tmp");
    r = ps2::steam::exchange(Way::export_, o);
    check(r.failed == 1 && r.backup.empty(), "no word of a copy when nothing was written over");
    fs::remove(dir / "sav_002.tmp"), ps2::steam::exchange(Way::export_, o);
    check(ps2::steam::exchange(Way::import, o).added == 1, "(one more)");
    // tidying, the whole way: an early save three times over
    steam::File young = made(12, 80, 100);
    set32(young.data, kBattles, 9), steam::put_crc(g_rules, young.data), write_file(dir / "sav_012", young.data), ps2::steam::exchange(Way::import, o);
    for (int i = 0; i < 2; ++i) go_on(young, 200 + static_cast<std::uint32_t>(i), 0x60, kWhen + 10 + i), write_file(dir / "sav_012", young.data), r = ps2::steam::exchange(Way::import, o);
    check(r.kept_both == 1 && r.copies == std::vector<std::string>{"card 12 0:01", "card 3 0:03"}, "an import names the older copies");
    const Bytes full = read_file(home / "card.ps2");
    r = ps2::steam::exchange(Way::tidy, o);
    check(r.error.empty() && r.copies.size() == 2 && read_file(ps2::os::path(r.backup) / "card.ps2") == full, "tidying removes them, and keeps the card from before");
    check(ps2::steam::exchange(Way::import, o).copies.empty(), "then there are none");
    const Bytes healthy = read_file(home / "card.ps2");
    // a card whose table is wrong and whose ECC is right: a save's clusters are said to be free. An import would write into them: it is refused
    change([](Bytes &c) {
        CardFiles k;
        k.open_card(c.data(), c.size());
        const std::uint8_t *entry = k.find(k.folder("BETEST-00001AB0101"), "BETEST-00001AB0101");
        const std::uint32_t cluster = saves::u32(entry + 16);
        std::uint8_t *table = k.page((9 + cluster / 256) * 2 + cluster % 256 / 128);
        table[cluster % 128 * 4 + 3] &= 0x7F, ps2::iop::sio2::page_ecc(table, table + 512);
    });
    const Bytes crossed = read_file(home / "card.ps2");
    write_file(dir / "sav_009", made(9, 90, 100).data);
    r = ps2::steam::exchange(Way::import, o);
    check(!r.error.empty() && read_file(home / "card.ps2") == crossed, "no save pays for another one, whatever is wrong with the card");
    write_file(home / "card.ps2", healthy);
    check(ps2::steam::exchange(Way::import, o).added == 1, "(with the table right it comes)");

#ifdef _WIN32
    // held open by another program, and write-protected
    plays(750, 0x56, kWhen + 7500);
    const auto folders = [&] { return std::distance(fs::directory_iterator(home / "card.steam-backups"), fs::directory_iterator()); };
    const auto then = folders();
    std::FILE *held = _wfsopen((dir / "sav_002").c_str(), L"rb", _SH_DENYRW);
    r = ps2::steam::exchange(Way::export_, o);
    check(held && !r.added && !r.updated && r.unread == std::vector<std::string>{"sav_002"} && r.backup.empty(), "a file that another program holds open");
    std::fclose(held);
    fs::permissions(dir / "sav_002", fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    r = ps2::steam::exchange(Way::export_, o);
    check(r.failed == 1 && !r.updated && r.backup.empty() && folders() == then, "a file that is write-protected stays, and no copy is left of it");
    fs::permissions(dir / "sav_002", fs::perms::owner_write, fs::perm_options::add);
    check(ps2::steam::exchange(Way::export_, o).updated == 1, "then it goes");
#endif
    // a game runs with the card: nothing is done on either side, and that is said by itself
    plays(800, 0x55, kWhen + 8000);
    const auto files_then = everything();
    {
        ps2::os::FileLock game;
        bool busy = false;
        std::string why;
        check(game.take(o.card + ".lock", busy, why), "(the game has its card)");
        for (const Way way : {Way::import, Way::export_, Way::tidy}) check(ps2::steam::exchange(way, o).why == Why::in_use && everything() == files_then, "a game runs with the card: not now");
    }
    check(ps2::steam::exchange(Way::export_, o).updated == 1, "then it goes");
    // a game that starts in the moment an import or export has the card waits for it
    {
        ps2::os::FileLock mine;
        bool busy = false;
        std::string why;
        check(mine.take(o.card + ".lock", busy, why), "(this has the card)");
        std::thread done([&] { std::this_thread::sleep_for(std::chrono::milliseconds(400)), mine.release(); });
        ps2::g_options.memcard_path = o.card, ps2::iop::sio2::reset();
        done.join();
        Bytes in_the_game;
        check(ps2::iop::sio2::card_image(in_the_game, true) && whole(in_the_game), "a game that starts just then gets its card");
    }
    std::error_code left;
    fs::remove_all(home, left);   // (Windows keeps the lock: the game has it now)
}
void test_young() {  // an early save, played on on the card and exported three times: two older copies among Steam's files
    using ps2::steam::Way;
    const fs::path home = g_work / "steam-test-young", dir = home / "young";
    fs::remove_all(home), fs::create_directories(dir), lists(home);
    steam::File young = made(4, 44, 100);
    set32(young.data, kBattles, 9), steam::put_crc(g_rules, young.data), write_file(dir / "sav_004", young.data);
    const ps2::steam::Options o{ps2::os::utf8(home / "card.ps2"), ps2::os::utf8(dir)};
    ps2::steam::Result r = ps2::steam::exchange(Way::import, o);
    for (int i = 1; i <= 3; ++i) {
        Bytes c = read_file(home / "card.ps2");
        play(c, Seen(c).all.at(0).name, 100 + static_cast<std::uint32_t>(i) * 10, static_cast<std::uint8_t>(i), kWhen + i), write_file(home / "card.ps2", c);
        r = ps2::steam::exchange(Way::export_, o);
    }
    check(r.added == 1 && r.copies == std::vector<std::string>{"sav_002 0:02", "sav_001 0:01"}, "an export names the older copies");
    const Bytes second = read_file(dir / "sav_001"), third = read_file(dir / "sav_002");
    r = ps2::steam::exchange(Way::tidy, o);
    check(r.error.empty() && r.copies.size() == 2 && !fs::exists(dir / "sav_001") && !fs::exists(dir / "sav_002") && fs::exists(dir / "sav_003") && read_file(dir / "sav_004") == young.data, "tidying removes them, and not the last one nor Steam's own");
    check(read_file(ps2::os::path(r.backup) / "sav_001") == second && read_file(ps2::os::path(r.backup) / "sav_002") == third, "they are kept in the folder of copies");
    fs::remove_all(home);
}
void test_bits_in_a_file() {  // one wrong bit in the card's file, wherever it is
    const fs::path home = g_work / "steam-test-bits";
    fs::remove_all(home), fs::create_directories(home / "loose"), lists(home);
    write_file(home / "loose/sav_004", made(4, 44, 100).data);
    Bytes card = new_card();
    in(card, {made(1, 2, 100), made(2, 3, 100), made(3, 4, 100)});
    const auto contents = [](Bytes &b) { CardFiles c; c.open_card(b.data(), b.size()); return c.contents(); };
    const auto were = contents(card);
    // the first cluster of files, the card's folder's cluster, the list of the table, the table (a save's words), the card's folder, a save
    for (const std::size_t at : {std::size_t{52}, std::size_t{60}, std::size_t{63}, std::size_t{16 * 528}, std::size_t{18 * 528 + 40}, std::size_t{18 * 528 + 43}, std::size_t{82 * 528 + 4}, std::size_t{84 * 528 + 80}, std::size_t{100 * 528 + 9}}) {
        Bytes b = card;
        b[at] ^= 0x40, write_file(home / "card.ps2", b);
        const bool good = ps2::steam::exchange(ps2::steam::Way::import, {ps2::os::utf8(home / "card.ps2"), ps2::os::utf8(home / "loose")}).added == 1;
        b = read_file(home / "card.ps2");
        const auto are = contents(b);
        check(good && whole(b) && std::all_of(were.begin(), were.end(), [&](const auto &f) { return std::find(are.begin(), are.end(), f) != are.end(); }), "one wrong bit at " + std::to_string(at) + ": the save comes in, the others are what they were");
    }
    fs::remove_all(home);
}

}

int main(int argc, char **argv) {
    g_work = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path();
    const fs::path names = g_work / "steam-test-names.txt";
    write_file(names, std::string(kNames));
    check(saves::read_list(ps2::os::utf8(names), "").empty() && rules_say(kSteam, g_rules).empty(), "the two lists");
    if (!failed) test_rules(), test_dates(), test_card(), test_there_and_back(), test_played_on(), test_from_the_card(), test_letters(), test_damage_and_room(), test_past(), test_other_games(), test_two_folders(), test_tidy(), test_bits(), test_newest(), test_links(), test_room(), test_folders(), test_young(), test_bits_in_a_file(), test_files();
    std::error_code error;
    fs::remove(names, error), fs::remove(g_work / "steam-test.txt", error);
    if (failed) std::printf("steam saves test: %d of %d checks failed\n", failed, checks);
    else std::printf("steam saves test: all %d checks passed\n", checks);
    return failed ? 1 : 0;
}
