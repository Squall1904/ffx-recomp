#pragma once
// The saves of a game's Steam version, and the same saves on this program's memory card: what is in both, how one becomes the other, and
// which one goes where. No files and no folders here (steam_saves.cpp has those), so tests can try all of it with saves they make up.
//
// The Steam version of Final Fantasy X writes the PlayStation 2 save (a header of 0x40 bytes, the game's state, a check), filled up with
// zeros. So a save goes over by its bytes. The list (PS2_STEAM_SAVES, games/<game>/assets/saves/steam.txt, one thing a line, # for a note)
// says where the few things are that the two do not do the same way:
//   home     SQUARE ENIX/...        its folder of saves, below Documents
//   file     ffx_###                the name of a save, ### its number
//   slots    0 199                  the number of the save the game makes by itself, and the last number
//   size     0x6900                 how long a file is there
//   save     0x64F8                 and how long on the card: what is after it is the Steam version's alone
//   check    0x40 0x64B8 0x1A       the check: from where, how much (its own place is the last 4 of these), and where it stands once more
//   slot     4 1                    the byte with the slot's number on the card, and what it always is in Steam's files
//   time     0x10                   the time played, in seconds
//   language 0x0C                   the language of the game that wrote it (the PlayStation 2 one leaves it 0)
//   names    0x638C 18 20           the characters' names: from where, how many, how long each. The last two bytes of each are the Steam
//                                   version's: the language of its letters, and 1 while it is the game's own name (it then writes that
//                                   name over it, in the language in use, on every load)
//   letters  9 10                   languages with their letters somewhere else in the font than language 1 has them
//   played   0xE8 0x0000FFFF        4 bytes only the Steam version uses, about the moment of the save, and what they are when there is
//                                   nothing to say: a save the player went on from on the card gets that
//   maps     0xFA 393               the map a load goes to (2 bytes), and how many maps the card's game knows: a save somewhere else stays out
//   disc     BESCES-50490 1         a disc and its language in Steam's numbers: a save goes on the card under the name of its language's disc
//   grows    0xFC 4                 a number that never goes down while one game is played: where, how many bytes. With two more numbers there are
//                                   several of them: how many, and how far apart
//   kept     0x3D50 4               bytes whose bits are never taken back in one game (things seen, learnt, found): the same four numbers
//   people   0x560C 18 0x94 0x50 0x14 ...   the characters: where, how many, how far apart; in each the number of battles, then other numbers
//                                   that never go down (4 bytes each)
//   gear     0x44DC 200 22 35 2 3 6 7   things that chance gives and that keep their place: where, how many, how far apart, how many of them
//                                   every game begins with, the byte with bit 0 on while there is one; and the bytes that change on it
//   history  0x3D54 30              a number of the line "grows" and how large it has to be before one save can pass for another one played on
//   near     300 0xFC 20            two saves with no more bytes than that that differ are one save and the same a little later; not counted: the
//                                   header, the names, and what is from there on, so many bytes (the time and where it was saved)
//   link     steam.dat              a small file in the save's folder on the card: which of Steam's files it is, and what that had that
//                                   the card's save has no place for
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "card_files.hpp"
#include "sha256.hpp"

namespace ps2::iop::saves::steam {

struct Rules {
    std::string home, link;
    Pattern file;
    int automatic = 0, last = 0;
    std::uint32_t size = 0, save = 0, start = 0, length = 0, again = 0, slot = 0, slot_is = 0, time = 0, language = 0, names = 0, name_count = 0, name_size = 0, played = 0, played_none = 0, map = 0, maps = 0;
    std::vector<int> letters;
    struct Disc {
        std::string name;
        int language;
    };
    std::vector<Disc> discs;
    struct Row {
        std::uint32_t at = 0, bytes = 0, count = 1, apart = 0;
    };
    std::vector<Row> grows, kept;
    std::uint32_t people = 0, person_count = 0, person_size = 0, history = 0, history_least = 0, gear = 0, gear_count = 0, gear_size = 0, gear_given = 0, gear_there = 0, near = 0, near_not = 0, near_length = 0;
    std::vector<std::uint32_t> gear_changes;
    std::vector<std::uint32_t> person;  // in each: the battles, then the others
};

// Returns what is wrong with the list, empty when it is good
inline std::string read_rules(const std::string &file, Rules &r) {
    r = {};
    std::ifstream in(os::path(file));
    if (!in) return "it cannot be read";
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        std::istringstream words(line);
        std::string what, word;
        if (!(words >> what) || what[0] == '#') continue;
        const auto number = [&](auto &out) { return static_cast<bool>(words >> word) && (out = static_cast<std::remove_reference_t<decltype(out)>>(std::strtoul(word.c_str(), nullptr, 0)), true); };
        bool good = true;
        if (what == "link") good = words >> r.link && r.link.size() < kName;
        else if (what == "home") std::getline(words >> std::ws, r.home), good = !r.home.empty();
        else if (what == "file") {
            good = static_cast<bool>(words >> word);
            const std::size_t at = word.find("###");
            good = good && at != std::string::npos && word.size() < kName;
            if (good) r.file = {}, std::memcpy(r.file.text, word.data(), word.size()), r.file.at = at;
        } else if (what == "slots") good = number(r.automatic) && number(r.last) && r.last < 1000 && r.last > 0;
        else if (what == "size") good = number(r.size) && r.size <= 0x100000;
        else if (what == "save") good = number(r.save);
        else if (what == "check") good = number(r.start) && number(r.length) && number(r.again);
        else if (what == "slot") good = number(r.slot) && number(r.slot_is);
        else if (what == "time") good = number(r.time);
        else if (what == "near") good = number(r.near) && number(r.near_not) && number(r.near_length);
        else if (what == "language") good = number(r.language);
        else if (what == "names") good = number(r.names) && number(r.name_count) && number(r.name_size) && r.name_size > 2 && r.name_size <= 64 && r.name_count <= 64;
        else if (what == "played") good = number(r.played) && number(r.played_none);
        else if (what == "maps") good = number(r.map) && number(r.maps);
        else if (what == "letters") for (int n; words >> n;) r.letters.push_back(n);
        else if (what == "disc") {
            Rules::Disc d;
            good = words >> d.name >> d.language && d.name.size() <= 12;
            r.discs.push_back(d);
        } else if (what == "grows" || what == "kept") {
            Rules::Row row;
            good = number(row.at) && number(row.bytes);
            if (good && words >> word) row.count = static_cast<std::uint32_t>(std::strtoul(word.c_str(), nullptr, 0)), good = number(row.apart);
            good = good && row.bytes && row.count && (what == "kept" || row.bytes <= 4) && row.bytes <= 0x10000 && row.count <= 0x10000 && row.apart <= 0x10000;
            (what == "grows" ? r.grows : r.kept).push_back(row);
        } else if (what == "people") {
            good = number(r.people) && number(r.person_count) && number(r.person_size) && r.person_count <= 256 && r.person_size <= 0x10000;
            for (std::uint32_t at = 0; good && number(at);) r.person.push_back(at), good = at + 4 <= r.person_size;
            good = good && !r.person.empty();
        } else if (what == "gear") {
            good = number(r.gear) && number(r.gear_count) && number(r.gear_size) && number(r.gear_given) && number(r.gear_there) && r.gear_count <= 0x1000 && r.gear_size <= 0x100 && r.gear_there < r.gear_size;
            for (std::uint32_t at = 0; good && number(at);) r.gear_changes.push_back(at);
        } else if (what == "history") good = number(r.history) && number(r.history_least);
        else return "the line \"" + what + "\" is not known";
        if (!good) return "the line \"" + what + "\" is not right";
    }
    if (!r.file.text[0] || r.home.empty() || r.link.empty() || r.discs.empty()) return "it has no \"file\", \"home\", \"link\" or \"disc\"";
    const std::uint32_t end = r.start + r.length;
    if (r.save > r.size || r.length < 8 || end > r.save || r.again + 2 > r.start || r.slot >= r.start || r.language >= r.start || r.time + 4 > r.start || r.names < r.start ||
        r.names + r.name_count * r.name_size > end - 4 || r.played < r.start || r.played + 4 > end - 4 || r.map + 2 > end)
        return "its numbers do not fit together";
    for (const std::vector<Rules::Row> *rows : {&r.grows, &r.kept})
        for (const Rules::Row &row : *rows)
            if (row.at < r.start || row.at + (row.count - 1) * row.apart + row.bytes > end - 4) return "a line \"grows\" or \"kept\" is outside of the save";
    if (r.grows.empty() || r.kept.empty() || r.person.empty() || r.people < r.start || r.people + r.person_count * r.person_size > end - 4 || r.history < r.start || r.history + 4 > end - 4 ||
        (r.gear && (r.gear < r.start || r.gear + r.gear_count * r.gear_size > end - 4)))
        return "it does not say what tells one game from another (\"grows\", \"kept\", \"people\", \"history\")";
    return {};
}

inline std::uint32_t crc_of(const Rules &r, const Bytes &b) {  // (its own place counts as 0)
    std::uint32_t crc = 0xFFFF;
    for (std::uint32_t i = r.start; i < r.start + r.length; ++i) crc = crc_step(crc, i + 4 < r.start + r.length ? b[i] : 0);
    return crc ^ 0xFFFFu;
}
inline std::uint32_t crc_in(const Rules &r, const Bytes &b) { return u32(b.data() + r.start + r.length - 4); }
inline void put_crc(const Rules &r, Bytes &b) {
    const std::uint32_t crc = crc_of(r, b);
    for (int i = 0; i < 4; ++i) b[r.start + r.length - 4 + static_cast<std::uint32_t>(i)] = static_cast<std::uint8_t>(crc >> i * 8);
    b[r.again] = static_cast<std::uint8_t>(crc), b[r.again + 1] = static_cast<std::uint8_t>(crc >> 8);
}

// What is wrong with a save, empty when nothing is. from_steam: a file of the Steam version, else one of the card
inline std::string wrong_with(const Rules &r, const Bytes &b, bool from_steam) {
    if (from_steam ? b.size() != r.size : b.size() < r.save)
        return "it has " + std::to_string(b.size()) + " bytes, a save has " + std::to_string(from_steam ? r.size : r.save);
    if (crc_of(r, b) != crc_in(r, b) || static_cast<std::uint32_t>(b[r.again] | b[r.again + 1] << 8) != crc_in(r, b)) return "it is damaged (its check does not fit)";
    return {};
}

// The letters of language 1 in the font of the languages of the line "letters", and back
inline std::uint8_t letter(std::uint8_t c, bool to_language_1) {
    static constexpr std::uint8_t kPairs[3][2] = {{0x3C, 0x3E}, {0x6A, 0x52}, {0x6C, 0x53}};
    if (to_language_1) {
        if (c >= 0x5A && c < 0x74) return static_cast<std::uint8_t>(c - 10);
        if (c >= 0x74 && c < 0x8E) return static_cast<std::uint8_t>(c - 4);
        for (const auto &p : kPairs) if (c == p[1]) return p[0];
    } else {
        if (c >= 0x50 && c < 0x6A) return static_cast<std::uint8_t>(c + 10);
        if (c >= 0x70 && c < 0x8A) return static_cast<std::uint8_t>(c + 4);
        for (const auto &p : kPairs) if (c == p[0]) return p[1];
    }
    return c;
}
inline void turn_letters(std::uint8_t *text, std::size_t size, bool to_language_1) {
    for (std::size_t i = 0; i < size && text[i]; ++i) text[i] = letter(text[i], to_language_1);
}
inline bool has_letters(const Rules &r, int language) { return std::find(r.letters.begin(), r.letters.end(), language) != r.letters.end(); }

inline Hash hash_of(const Bytes &b, std::size_t size) { return sha256(b.data(), std::min(size, b.size())); }

// The small file beside a save on the card
struct Link {
    enum Came : std::uint8_t { found, imported, exported };  // the last time both were the same: they were already; the card's is from there; there's is from the card
    struct Place {                   // the save in one folder of Steam's: another PC's, another player's have files with the same numbers
        std::uint32_t number = 0;
        std::uint64_t folder = 0;
        Hash steam{}, card{};        // each of the two when they were last the same game
        Came came = found;
        bool old = false;            // the save has another file there by now, or another save has this one: only known for tidy()
    };
    static constexpr std::size_t kLive = 8, kOld = 24;
    std::vector<Place> places;       // the last used first
    Hash card{};                     // the card's save that the rest belongs to:
    Bytes header, names, played, tail;  // as Steam's file had them; the tail (all of it after the save) empty when it is all zeros

    const Place *in(std::uint64_t folder) const {
        for (const Place &p : places) if (p.folder == folder && !p.old) return &p;
        return nullptr;
    }
    void retire(std::uint64_t folder) { for (Place &p : places) if (p.folder == folder) p.old = true; }
    void set(const Place &p) {
        retire(p.folder);
        std::erase_if(places, [&](const Place &q) { return q.folder == p.folder && q.number == p.number; });
        places.insert(places.begin(), p);
        std::size_t live = 0, old = 0;
        std::erase_if(places, [&](const Place &q) { return q.old ? ++old > kOld : ++live > kLive; });
    }
    Bytes bytes() const {
        Bytes out{'S', 'T', 'E', 'A', 'M', 'S', 'V', '3'};
        const auto put = [&](std::uint64_t v, int n) { for (int i = 0; i < n; ++i) out.push_back(static_cast<std::uint8_t>(v >> i * 8)); };
        const auto hash = [&](const Hash &h) { out.insert(out.end(), h.begin(), h.end()); };
        put(places.size(), 4);
        for (const Place &p : places) put(p.number, 4), put(p.folder, 8), hash(p.steam), hash(p.card), put(p.came, 1), put(p.old, 1);
        hash(card);
        for (const Bytes *b : {&header, &names, &played, &tail}) put(b->size(), 4), out.insert(out.end(), b->begin(), b->end());
        return out;
    }
    bool read(const Rules &r, const Bytes &in) {
        *this = {};
        std::size_t at = 8;
        bool good = in.size() >= 8;
        const auto take = [&](int n) { std::uint64_t v = 0; if (!(good = good && at + static_cast<std::size_t>(n) <= in.size())) return v; for (int i = 0; i < n; ++i) v |= static_cast<std::uint64_t>(in[at++]) << i * 8; return v; };
        const auto hash = [&] { Hash h{}; if ((good = good && at + 32 <= in.size())) std::memcpy(h.data(), in.data() + at, 32), at += 32; return h; };
        if (good && std::memcmp(in.data(), "STEAMSV3", 8) == 0) {
            const std::uint64_t n = take(4);
            good = good && n <= kLive + kOld;
            for (std::uint64_t i = 0; good && i < n; ++i) {
                Place p;
                p.number = static_cast<std::uint32_t>(take(4)), p.folder = take(8), p.steam = hash(), p.card = hash(), p.came = static_cast<Came>(take(1) % 3), p.old = take(1) != 0;
                places.push_back(p);
            }
            card = hash();
        } else return false;
        for (Bytes *b : {&header, &names, &played, &tail}) {
            const std::uint64_t n = take(4);
            if (!(good = good && n <= in.size() - at)) return false;
            b->assign(in.begin() + static_cast<std::ptrdiff_t>(at), in.begin() + static_cast<std::ptrdiff_t>(at + n)), at += n;
        }
        return header.size() == r.start && names.size() == r.name_count * r.name_size && played.size() == 4 && (tail.empty() || tail.size() == r.size - r.save);
    }
};

// A name of the Steam version as the card's save has it
inline void name_for_card(const Rules &r, std::uint8_t *name) {
    std::uint8_t &language = name[r.name_size - 2];
    if (has_letters(r, language)) turn_letters(name, r.name_size - 2, true), language = 1;
}

// Steam's file -> the save of the card, and in `link` what the card has no place for. `b` is whole (wrong_with)
inline Bytes to_card(const Rules &r, const Bytes &b, int slot, Link &link) {  // (the link's places stay)
    link.header.assign(b.begin(), b.begin() + r.start);
    link.names.assign(b.begin() + r.names, b.begin() + r.names + r.name_count * r.name_size);
    link.played.assign(b.begin() + r.played, b.begin() + r.played + 4);
    link.tail.assign(b.begin() + r.save, b.end());
    if (std::all_of(link.tail.begin(), link.tail.end(), [](std::uint8_t v) { return !v; })) link.tail.clear();
    Bytes out(b.begin(), b.begin() + r.save);
    out[r.slot] = static_cast<std::uint8_t>(slot);
    // (the name in the header is the first character's, once more, up to the header's end)
    if (has_letters(r, b[r.language])) turn_letters(out.data() + 0x20, r.start > 0x20 ? r.start - 0x20 : 0, true);
    for (std::uint32_t i = 0; i < r.name_count; ++i) name_for_card(r, out.data() + r.names + i * r.name_size);
    put_crc(r, out);
    link.card = hash_of(out, r.save);
    return out;
}

// The save of the card -> Steam's file. `link`: the one beside it, if there is one. `language`: of the disc that made the save.
// A save that is as it came from Steam becomes the very same file again
inline Bytes to_steam(const Rules &r, const Bytes &b, const Link *link, int language) {
    Bytes out(b.begin(), b.begin() + r.save);
    out.resize(r.size, 0);
    const bool as_it_came = link && link->card == hash_of(b, r.save);
    if (link && !link->tail.empty()) std::copy(link->tail.begin(), link->tail.end(), out.begin() + r.save);
    if (as_it_came) {
        std::copy(link->header.begin(), link->header.end(), out.begin());
        std::copy(link->names.begin(), link->names.end(), out.begin() + r.names);
        std::copy(link->played.begin(), link->played.end(), out.begin() + r.played);
        put_crc(r, out);
        return out;
    }
    if (link) language = link->header[r.language];
    out[r.slot] = static_cast<std::uint8_t>(r.slot_is), out[r.language] = static_cast<std::uint8_t>(language);
    if (has_letters(r, language)) turn_letters(out.data() + 0x20, r.start > 0x20 ? r.start - 0x20 : 0, false);
    for (int i = 0; i < 4; ++i) out[r.played + static_cast<std::uint32_t>(i)] = static_cast<std::uint8_t>(r.played_none >> i * 8);
    for (std::uint32_t i = 0; i < r.name_count; ++i) {
        std::uint8_t *name = out.data() + r.names + i * r.name_size;
        if (link) {  // a name nobody changed keeps what the Steam version noted about it
            const std::uint8_t *was = link->names.data() + i * r.name_size;
            Bytes came(was, was + r.name_size);
            name_for_card(r, came.data());
            if (std::strncmp(reinterpret_cast<const char *>(name), reinterpret_cast<const char *>(came.data()), r.name_size - 2) == 0) {
                std::memcpy(name, was, r.name_size);
                continue;
            }
        }
        name[r.name_size - 2] = language == 0 ? 0 : 1, name[r.name_size - 1] = 0;  // the player's own: left as it is
    }
    put_crc(r, out);
    return out;
}

// ---- the same game? ----

inline std::uint32_t number_at(const Bytes &b, std::uint32_t at, std::uint32_t bytes) {
    std::uint32_t v = 0;
    for (std::uint32_t i = 0; i < bytes; ++i) v |= static_cast<std::uint32_t>(b[at + i]) << i * 8;
    return v;
}
// A name the player gave (the first character's) is there from the start and never changes: another name is another game. The first of
// the two bytes the Steam version has for itself tells whose letters they are
inline bool same_first_name(const Rules &r, const Bytes &a, const Bytes &b) {
    Bytes x(a.begin() + r.names, a.begin() + r.names + r.name_size), y(b.begin() + r.names, b.begin() + r.names + r.name_size);
    name_for_card(r, x.data()), name_for_card(r, y.data());
    return std::strncmp(reinterpret_cast<const char *>(x.data()), reinterpret_cast<const char *>(y.data()), r.name_size - 2) == 0;
}

// Whether two saves are from one game, whichever way each went since: by what two games do not have in common but by accident.
// The numbers of the characters who fought: every one that is the same in both, and large, is one more chance in as many. And the equipment in
// the same place of the list, which fights leave behind by chance and which stays there until it is sold: a chance in four for each piece, for
// some of it lies in chests or is sold in shops, the same for everybody.
// Measured on the saves of five games: two saves of different games came to 2^22 at the most (once in 7054 pairs, then 2^18). In one game with
// 110 saves, from its first minutes to 62 hours, 161 of 193 pairs with less than an hour between them came to 2^28 and more, 516 of 811 with
// less than five.
inline bool one_game(const Rules &r, const Bytes &a, const Bytes &b) {
    if (!same_first_name(r, a, b)) return false;
    double agreed = 0;
    int times = 0;
    for (std::uint32_t p = 0; p < r.person_count; ++p) {
        const std::uint32_t person = r.people + p * r.person_size;
        if (number_at(a, person + r.person[0], 4) < 8) continue;  // (who hardly fought has the numbers every game begins with)
        for (const std::uint32_t at : r.person)
            if (const std::uint32_t v = number_at(a, person + at, 4); v >= 8 && v == number_at(b, person + at, 4)) agreed += std::log2(1.0 + v), ++times;
    }
    for (std::uint32_t i = r.gear_given; i < r.gear_count; ++i) {
        const std::uint8_t *x = a.data() + r.gear + i * r.gear_size, *y = b.data() + r.gear + i * r.gear_size;
        bool same = x[r.gear_there] & 1 && y[r.gear_there] & 1;
        for (std::uint32_t k = 0; same && k < r.gear_size; ++k) same = x[k] == y[k] || std::find(r.gear_changes.begin(), r.gear_changes.end(), k) != r.gear_changes.end();
        if (same) agreed += 2, ++times;
    }
    return agreed >= 28 && times >= 2;
}

// Whether `now` can be `was` played on. no: what never goes down in one game has gone down, or something seen, learnt or found is missing (in
// 5995 pairs of one game that never was so). maybe: nothing speaks against it. That is not enough: a finished game has everything and the
// highest numbers, so it can be any other game played on, and in a game's first hours all games are alike. yes: they are one game (one_game),
// too, with some past to tell by. Only then one save takes the place of the other without being asked.
enum class Past { no, maybe, yes };
inline Past goes_on(const Rules &r, const Bytes &was, const Bytes &now) {
    if (!same_first_name(r, was, now)) return Past::no;
    for (const Rules::Row &row : r.grows)
        for (std::uint32_t i = 0; i < row.count; ++i)
            if (number_at(now, row.at + i * row.apart, row.bytes) < number_at(was, row.at + i * row.apart, row.bytes)) return Past::no;
    for (std::uint32_t p = 0; p < r.person_count; ++p)
        for (const std::uint32_t at : r.person)
            if (number_at(now, r.people + p * r.person_size + at, 4) < number_at(was, r.people + p * r.person_size + at, 4)) return Past::no;
    for (const Rules::Row &row : r.kept)
        for (std::uint32_t i = 0; i < row.count; ++i)
            for (std::uint32_t k = 0; k < row.bytes; ++k)
                if (was[row.at + i * row.apart + k] & ~now[row.at + i * row.apart + k]) return Past::no;
    return number_at(was, r.history, 4) >= r.history_least && one_game(r, was, now) ? Past::yes : Past::maybe;
}

// Whether `was` is certainly an earlier state of `now`, also in a game's first hours: when they are nearly the same save. Of the same five games
// two saves of different ones differ in 805 bytes at the least, their first hours too; one game's less than an hour apart in 575 at the most
// (260 in its first hours), half of them in 145 or fewer.
inline bool older_state(const Rules &r, const Bytes &was, const Bytes &now) {
    const Past past = goes_on(r, was, now);
    if (past != Past::maybe) return past == Past::yes;
    std::uint32_t differ = 0;
    for (std::uint32_t i = r.start; i < r.start + r.length - 4; ++i)
        if (was[i] != now[i] && (i < r.near_not || i >= r.near_not + r.near_length) && (i < r.names || i >= r.names + r.name_count * r.name_size)) ++differ;
    return differ <= r.near;
}

// ---- which goes where ----

inline Date date_of(std::time_t t) {  // days since 1970 to a date: https://howardhinnant.github.io/date_algorithms.html (public domain)
    t += 9 * 3600;
    const std::int64_t days = t / 86400 + 719468, era = days / 146097, seconds = t % 86400;
    const unsigned doe = static_cast<unsigned>(days - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const unsigned day = doy - (153 * mp + 2) / 5 + 1, month = mp < 10 ? mp + 3 : mp - 9, year = yoe + static_cast<unsigned>(era) * 400 + (month <= 2);
    Date d;
    d.raw[1] = static_cast<std::uint8_t>(seconds % 60), d.raw[2] = static_cast<std::uint8_t>(seconds / 60 % 60), d.raw[3] = static_cast<std::uint8_t>(seconds / 3600);
    d.raw[4] = static_cast<std::uint8_t>(day), d.raw[5] = static_cast<std::uint8_t>(month), d.raw[6] = static_cast<std::uint8_t>(year), d.raw[7] = static_cast<std::uint8_t>(year >> 8);
    return d;
}
inline std::time_t time_of(const Date &d) {  // 0: not a date
    const int year = d.raw[6] | d.raw[7] << 8, month = d.raw[5], day = d.raw[4];
    if (year < 1970 || year > 2999 || month < 1 || month > 12 || day < 1 || day > 31 || d.raw[3] > 23 || d.raw[2] > 59 || d.raw[1] > 59) return 0;
    const std::int64_t y = month <= 2 ? year - 1 : year, era = y / 400, yoe = y - era * 400, doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    return static_cast<std::time_t>((era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468) * 86400 + d.raw[3] * 3600 + d.raw[2] * 60 + d.raw[1] - 9 * 3600);
}

struct File {  // one of Steam's
    int number = 0;
    Bytes data;
    std::time_t changed = 0;
    std::string wrong;  // why it cannot be used
    bool unread = false;  // it is there, and cannot be read just now: nobody knows what is in it
};

struct Report {
    int added = 0, updated = 0, same = 0, kept_both = 0, older = 0, damaged = 0, full = 0, failed = 0;
    std::vector<std::string> lines;  // what happened to each save, in English, for the log
    std::vector<std::string> unread;   // Steam's files that could not be read
    std::vector<std::string> copies;   // tidy: the older copies, "card <file, as the game counts>" or Steam's file, each with the time played, "h:mm"
    std::vector<std::string> touched;  // the saves on the card that are not what they were any more
    int moved() const { return added + updated; }
};

struct CardSave {
    std::string name, disc;
    int slot = 0, language = 0;
    Bytes data;
    std::time_t changed = 0;
    std::string wrong;
    bool linked = false;
    Link link;
    bool is(const Hash &h) const { return wrong.empty() && hash_of(data, data.size()) == h; }
    const Link::Place *in(std::uint64_t folder) const { return linked ? link.in(folder) : nullptr; }
    const Link *known() const { return linked ? &link : nullptr; }
};

// The game's saves on the card (as it is in its file: every save under the name of the disc that made it)
inline std::vector<CardSave> card_saves(const Rules &r, const Names &n, const CardFiles &card) {
    std::vector<CardSave> out;
    for (const SaveFolder &f : card.folders())
        for (const std::string &disc : n.names) {
            CardSave s;
            for (s.slot = 0; s.slot < n.slots; ++s.slot) {
                char folder[kName];
                with_slot(n.folder, s.slot, folder);
                if (f.name == disc + folder) break;
            }
            if (s.slot == n.slots) continue;
            s.name = f.name, s.disc = disc, s.changed = time_of(f.changed);
            for (const Rules::Disc &d : r.discs) if (d.name == disc) s.language = d.language;
            if (!card.read(f.entry, s.name, s.data)) s.wrong = "its file cannot be read";
            else s.wrong = wrong_with(r, s.data, false);
            // a disc with its texts in two languages: the bit in the save says which (save_names.hpp)
            if (s.wrong.empty() && s.language == 0 && n.language_at && s.data[n.language_at] & n.language_mask) s.language = 1;
            if (s.wrong.empty()) s.data.resize(r.save);
            if (Bytes link; card.read(f.entry, r.link, link)) s.linked = s.link.read(r, link);
            out.push_back(std::move(s));
            break;
        }
    return out;
}

inline std::string steam_name(const Rules &r, int number) {
    std::string name = r.file.text;
    for (int i = 2; i >= 0; --i, number /= 10) name[r.file.at + static_cast<std::size_t>(i)] = static_cast<char>('0' + number % 10);
    return name;
}
// The number in a file's name, -1: it is not the name of one of Steam's saves
inline int steam_number(const Rules &r, const std::string &name) {
    for (int i = 0; i <= r.last; ++i) if (name == steam_name(r, i)) return i;
    return -1;
}
// Whether a save of the card and one of Steam's files are the same game at the same moment, whatever each side noted for itself
inline bool same_game(const Rules &r, const Bytes &card, const Bytes &file) {
    Link link;
    const Bytes other = to_card(r, file, 0, link);
    for (std::uint32_t i = r.start; i < r.start + r.length - 4; ++i) {
        if (card[i] == other[i] || (i >= r.played && i < r.played + 4)) continue;
        if (i < r.names || i >= r.names + r.name_count * r.name_size || (i - r.names) % r.name_size < r.name_size - 2) return false;
    }
    return true;
}

// The save on the card is that file of Steam's from now on, in that folder; no other save is. False: the card is full
inline bool set_place(const Rules &r, CardFiles &card, std::vector<CardSave> &have, CardSave &s, std::uint64_t folder, const File &f, Link::Came came) {
    const auto keep = [&](CardSave &x) {
        const Bytes now = x.link.bytes();
        std::uint8_t *in = card.folder(x.name);
        return in && card.room_for(in, r.link, now.size()) <= card.free_clusters() && card.write(in, r.link, now, date_of(x.changed));
    };
    for (CardSave &x : have)
        if (const Link::Place *p = &x == &s ? nullptr : x.in(folder); p && p->number == static_cast<std::uint32_t>(f.number)) {
            x.link.retire(folder);
            if (!keep(x)) return false;
        }
    to_card(r, f.data, s.slot, s.link);
    s.link.card = hash_of(s.data, s.data.size()), s.linked = true;
    s.link.set({static_cast<std::uint32_t>(f.number), folder, hash_of(f.data, r.size), s.link.card, came, false});
    return keep(s);
}
// Both sides have the same game: noted too, unless the save already has a file with that game in this folder (Steam can have it twice)
inline void note_same(const Rules &r, CardFiles &card, std::vector<CardSave> &have, CardSave &s, std::uint64_t folder, const File &f, const std::vector<File> &files) {
    if (const Link::Place *p = s.in(folder); p && s.is(p->card))
        for (const File &other : files)
            if (p->number == static_cast<std::uint32_t>(other.number) && other.wrong.empty() && p->steam == hash_of(other.data, r.size)) return;
    set_place(r, card, have, s, folder, f, Link::found);
}

// Steam's files -> the card. `folder`: which one they are from. Nothing on the card is lost: a save is only written over when it is still as
// it was when it was last the same as that file of that folder, and the file is the same game played on (goes_on: yes). Anything else comes in
// beside it. newest: of two that went on from one save (one_game) the one saved last takes the place of the other. Returns false when something
// could not be written (the card as it was is then in the caller's hands).
inline bool import(const Rules &r, const Names &n, Bytes &image, std::uint64_t folder, const std::vector<File> &files, bool newest, Report &out) {
    CardFiles card;
    if (!card.open_card(image.data(), image.size())) return false;
    std::vector<CardSave> have = card_saves(r, n, card);
    std::vector<const File *> order;
    for (const File &f : files) order.push_back(&f);
    // the save the game made by itself comes last: the others get the place in the list that goes with their number
    std::stable_sort(order.begin(), order.end(), [&](const File *a, const File *b) { return (a->number == r.automatic) < (b->number == r.automatic); });
    for (const File *f : order) {
        const std::string name = steam_name(r, f->number);
        if (f->unread) {
            out.unread.push_back(name), out.lines.push_back(name + ": left out, it cannot be read just now");
            continue;
        }
        if (!f->wrong.empty()) {
            ++out.damaged, out.lines.push_back(name + ": left out, " + f->wrong);
            continue;
        }
        if (r.maps && static_cast<std::uint32_t>(f->data[r.map] | f->data[r.map + 1] << 8) >= r.maps) {
            ++out.damaged, out.lines.push_back(name + ": left out, it was made in a place only the Steam version has");
            continue;
        }
        const auto here = [&](const CardSave &s) { const Link::Place *p = s.in(folder); return p && p->number == static_cast<std::uint32_t>(f->number); };
        std::size_t mine = have.size(), equal = have.size();
        for (std::size_t i = 0; i < have.size(); ++i) {
            if (here(have[i])) mine = i;
            if (have[i].wrong.empty() && same_game(r, have[i].data, f->data) && (equal == have.size() || here(have[i]))) equal = i;
        }
        if (equal < have.size()) {
            note_same(r, card, have, have[equal], folder, *f, files);
            ++out.same, out.lines.push_back(name + ": already on the card, " + have[equal].name);
            continue;
        }
        bool over = false;
        if (mine < have.size()) {
            const CardSave &s = have[mine];
            const Link::Place place = *s.in(folder);
            if (place.steam == hash_of(f->data, r.size)) {
                ++out.same, out.lines.push_back(name + ": nothing new since it was the same as " + s.name + " on the card");
                continue;
            }
            if (s.is(place.card) && goes_on(r, s.data, f->data) == Past::yes) over = true;
            else if (newest && s.wrong.empty() && one_game(r, s.data, f->data) && f->changed != s.changed) {
                if (f->changed < s.changed) {
                    ++out.older, out.lines.push_back(name + ": left out, " + s.name + " on the card is newer");
                    continue;
                }
                over = true;
            }
        }
        CardSave now;
        if (over) {
            now = have[mine];
        } else {
            std::vector<bool> used(static_cast<std::size_t>(n.slots));
            for (const CardSave &s : have) used[static_cast<std::size_t>(s.slot)] = true;
            now.slot = f->number > r.automatic && f->number - r.automatic - 1 < n.slots ? f->number - r.automatic - 1 : 0;
            if (used[static_cast<std::size_t>(now.slot)]) now.slot = static_cast<int>(std::find(used.begin(), used.end(), false) - used.begin());
            if (now.slot >= n.slots) {
                ++out.full, out.lines.push_back(name + ": left out, the game's list of saves is full");
                continue;
            }
            now.disc = r.discs.front().name;
            for (const Rules::Disc &d : r.discs) if (d.language == f->data[r.language]) now.disc = d.name;
            char numbered[kName];
            with_slot(n.folder, now.slot, numbered);
            now.name = now.disc + numbered;
        }
        for (const Rules::Disc &d : r.discs) if (d.name == now.disc) now.language = d.language;
        now.data = to_card(r, f->data, now.slot, now.link), now.linked = true, now.changed = f->changed;
        const Date when = date_of(f->changed);
        std::uint8_t *in = over ? card.folder(now.name) : nullptr;
        // (the small file: with this place in it, at the most as large as it is now and one more)
        const std::size_t link = now.link.bytes().size() + 96;
        if ((over ? card.room_for(in, now.name, now.data.size()) + card.room_for(in, r.link, link) : card.room_for_new(now.data.size(), link)) > card.free_clusters()) {
            ++out.full, out.lines.push_back(name + ": left out, the memory card is full");
            continue;
        }
        if (!over) in = card.make_folder(now.name, when);
        if (!in || !card.write(in, now.name, now.data, when)) return false;
        out.lines.push_back(name + (over ? ": brought up to date in " : ": new on the card as ") + now.name), out.touched.push_back(now.name);
        ++(over ? out.updated : out.added), out.kept_both += mine < have.size() && !over;
        if (over) have[mine] = std::move(now);
        else mine = have.size(), have.push_back(std::move(now));
        if (!set_place(r, card, have, have[mine], folder, *f, Link::imported)) return false;  // (two saves now: the older one is not this file any more)
    }
    return true;
}

// The card's saves -> Steam's files, each through `write` (which says what went wrong; the others go on). The same rules the other way round;
// the save the Steam version makes by itself is never written over (it does that itself as soon as it is played). "Already there" is only
// said of a file with the same game in it. The card changes too: its small files.
inline bool export_(const Rules &r, const Names &n, Bytes &image, std::uint64_t folder, const std::vector<File> &files, bool newest, const std::function<std::string(const File &)> &write, Report &out) {
    CardFiles card;
    if (!card.open_card(image.data(), image.size())) return false;
    std::vector<File> there = files;
    const auto numbered = [&](std::uint32_t number) -> File * {
        for (File &f : there) if (static_cast<std::uint32_t>(f.number) == number) return &f;
        return nullptr;
    };
    for (const File &f : files) if (f.unread) out.unread.push_back(steam_name(r, f.number)), out.lines.push_back(out.unread.back() + ": it cannot be read just now");
    std::vector<CardSave> have = card_saves(r, n, card);
    for (CardSave &s : have) {
        if (!s.wrong.empty()) {
            ++out.damaged, out.lines.push_back(s.name + ": left out, " + s.wrong);
            continue;
        }
        const Link::Place *known = s.in(folder);
        const Link::Place place = known ? *known : Link::Place{};
        if (const File *f = known ? numbered(place.number) : nullptr; f && f->unread) {   // (it may be this very save)
            out.lines.push_back(s.name + ": left out, " + steam_name(r, f->number) + " is its file");
            continue;
        }
        const File *equal = nullptr;
        for (const File &f : there) if (f.wrong.empty() && same_game(r, s.data, f.data) && (!equal || place.number == static_cast<std::uint32_t>(f.number))) equal = &f;
        if (equal) {
            ++out.same, out.lines.push_back(s.name + ": already there, " + steam_name(r, equal->number));
            note_same(r, card, have, s, folder, *equal, there);
            continue;
        }
        File now;
        now.number = -1, now.data = to_steam(r, s.data, s.known(), s.language), now.changed = s.changed;
        const bool ours = known && place.number != static_cast<std::uint32_t>(r.automatic) && place.number <= static_cast<std::uint32_t>(r.last);
        File *mine = ours ? numbered(place.number) : nullptr;
        bool over = false;
        if (mine && mine->wrong.empty()) {
            if (place.steam == hash_of(mine->data, r.size) && goes_on(r, mine->data, now.data) == Past::yes) over = true;
            else if (newest && one_game(r, mine->data, now.data) && s.changed != mine->changed) {
                if (s.changed < mine->changed) {
                    ++out.older, out.lines.push_back(s.name + ": left out, " + steam_name(r, mine->number) + " is newer");
                    continue;
                }
                over = true;
            }
        }
        if (over || (ours && !mine)) now.number = static_cast<int>(place.number);  // (its file is not there any more: the same number again)
        for (int i = 0; i <= r.last && now.number < 0; ++i) if (i != r.automatic && !numbered(static_cast<std::uint32_t>(i))) now.number = i;
        if (now.number < 0) {
            ++out.full, out.lines.push_back(s.name + ": left out, the Steam version has no free place");
            continue;
        }
        const std::string name = steam_name(r, now.number);
        if (const std::string why = write(now); !why.empty()) {
            ++out.failed, out.lines.push_back(s.name + ": not written, " + why);
            continue;
        }
        out.lines.push_back(s.name + (over ? ": brought up to date in " : ": new as ") + name);
        ++(over ? out.updated : out.added), out.kept_both += mine && !over;
        if (over) *mine = now;
        else there.push_back(now);
        set_place(r, card, have, s, folder, now, Link::exported);  // (no room for it: the save is there all the same, and the next time both are the same game)
    }
    return true;
}

// Older copies: saves that were kept because nobody could tell (goes_on: maybe), and that are certainly an earlier state of one that stays
// (older_state). They go when the player wants it. On the card: a save that is still, to the byte, what an import brought from a file, when a
// later one came from the same file since. In Steam's folder: a file that is still, to the byte, what an export wrote there, when its save has
// a later file there. Never a save the player made or played on, never a file the Steam version wrote. A copy that went over since has a second
// one there: both go, or none. `remove` takes a file of Steam's away (and says what went wrong); none: nothing goes, they are only named.
inline bool tidy(const Rules &r, const Names &n, Bytes &image, std::uint64_t folder, const std::vector<File> &files, const std::function<std::string(const File &)> &remove, Report &out) {
    CardFiles card;
    if (!card.open_card(image.data(), image.size())) return false;
    const auto numbered = [&](std::uint32_t number) -> const File * {
        for (const File &f : files) if (static_cast<std::uint32_t>(f.number) == number && f.wrong.empty()) return &f;
        return nullptr;
    };
    const std::vector<CardSave> have = card_saves(r, n, card);
    const auto as_exported = [&](const Link::Place &p) -> const File * {  // the file, when it still is what an export wrote
        const File *f = p.came == Link::exported && p.number != static_cast<std::uint32_t>(r.automatic) ? numbered(p.number) : nullptr;
        return f && hash_of(f->data, r.size) == p.steam ? f : nullptr;
    };
    struct Old { const CardSave *save; const File *file; std::string later; };  // (one of the two may be nothing)
    std::vector<Old> olds;
    for (const CardSave &s : have) {
        if (!s.linked || !s.wrong.empty()) continue;
        const Link::Place *own = s.in(folder);
        for (const Link::Place &p : s.link.places) {
            if (p.folder != folder || !p.old) continue;
            // the save is what came from a file, and that file went on. An export may have given it another file since: that one goes with it
            if (p.came == Link::imported && s.is(p.card) && (!own || as_exported(*own)))
                for (const CardSave &later : have)
                    if (const Link::Place *q = &later == &s ? nullptr : later.in(folder); q && q->number == p.number && later.wrong.empty() && older_state(r, s.data, later.data)) {
                        olds.push_back({&s, own ? as_exported(*own) : nullptr, later.name});
                        break;
                    }
            // the file is what an export wrote, and the save went on. An import may have brought it back since: that save goes with it
            if (const File *f = as_exported(p)) {
                const CardSave *back = nullptr;
                bool taken = false;  // (it is another save's file by now: then it is no copy)
                for (const CardSave &x : have)
                    if (const Link::Place *q = x.in(folder); q && q->number == p.number) taken = back || q->came != Link::imported || !x.is(q->card), back = &x;
                const File *later = own ? numbered(own->number) : nullptr;
                if (!taken && later && older_state(r, f->data, later->data)) olds.push_back({back, f, steam_name(r, later->number)});
            }
        }
    }
    const auto time = [&](const Bytes &b) { const std::uint32_t t = u32(b.data() + r.time) / 60; return " " + std::to_string(t / 60) + (t % 60 < 10 ? ":0" : ":") + std::to_string(t % 60); };
    for (const Old &old : olds) {
        if (old.file && remove) {
            if (const std::string why = remove(*old.file); !why.empty()) {
                ++out.failed, out.lines.push_back(steam_name(r, old.file->number) + ": not removed, " + why);
                continue;
            }
            out.lines.push_back(steam_name(r, old.file->number) + ": removed, an older copy of " + old.later);
        }
        if (old.file) out.copies.push_back(steam_name(r, old.file->number) + time(old.file->data));
        if (!old.save) continue;
        out.copies.push_back("card " + std::to_string(old.save->slot + 1) + time(old.save->data));
        if (!remove) continue;
        out.lines.push_back(old.save->name + ": removed from the card, an older copy of " + old.later), out.touched.push_back(old.save->name);
        if (!card.remove_folder(old.save->name)) return false;
    }
    return true;
}

}
