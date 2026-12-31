#pragma once
// One memory card for a game's discs of every region.
//
// A PS2 game keeps each save in a folder named after its own disc: BESCES-50490FF090600 is Europe, the disc SCES-50490, slot 00. So the
// German disc of a game does not list a save made with the English one, even when what is inside is the same. PS2_SAVE_NAMES names a list
// (one for each game: which names are the same game, and where the slot's number stands); with it the game is given its card with the
// others' folders under its own disc's name, so it lists them, loads them and saves over them as its own.
//
// The card's file on the PC never has those names: every save stays there under the name of the disc that made it, whichever disc saved
// over it last. So the file still works with that disc, in PCSX2, on a console, and with versions of this program from before this. Only
// names change on the way (in the folder of the card and in the save's own; and the slot's number, when it is another one, where the game
// writes it), and the ECC of the pages they are in; nothing else of what the game wrote in a save does.
//
// Two saves with the same slot number (one of each disc) cannot both have it: the disc's own keeps its number, the other is given the first
// free one. The game shows the slots it finds and saves to a new one in the first gap, so a number is only a place in its list.
//
// The list, one thing a line, # at the start of a line for a note:
//   names  BESCES-50490 BESCES-50492 ...   the game's names, region by region; the one of the running disc is found by its program
//   folder FF0906##                        what follows the name in a save's folder, ## where the slot's number is
//   file   010906##.ico                    a file in the folder with the number in its name (the file named as the folder needs no line)
//   byte   4                               the byte of a save (of the file named as its folder) that has the slot's number too
//   slots  99                              how many slots the game knows, 99 being 00 to 98 (100 without this line)
//   bit    SLPS-25088 0x3D4E 0x01 0x40 0x64B8 0x1A 0x1F
//          with that disc, a save another one made comes with this bit on (where in the save, which), and the save's check made right for
//          it (CRC-16, in the last 4 of the 0x64B8 bytes from 0x40, and its 2 bytes again at 0x1A). The last number, if there is one: where
//          the save has the same bit once more, outside of the check (the game's list of saves goes by it). Final Fantasy X International: the
//          language of the texts, Japanese with the bit off; no other disc sets it, and a save made with one of them opened in Japanese.
//          In the card's file it stays off
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ps2/os.hpp"

namespace ps2::iop::sio2 {
void page_ecc(const std::uint8_t *data, std::uint8_t *spare);
}

namespace ps2::iop::saves {

constexpr std::uint32_t kPage = 528, kPagesOnCard = 0x4000, kNameAt = 0x40, kName = 32;

struct Pattern {  // "010906##.ico": the text, and where the two digits go
    char text[kName] = {};
    std::size_t at = 0;
};

struct Moved {                            // a save of another disc, as the game sees it
    char was[kName] = {}, now[kName] = {};  // its folder's name in the card's file, and for the game
    int was_slot = 0, now_slot = 0;
    std::uint8_t made[8] = {};            // when the folder was made: a folder made since under the same name is another save
    bool had_bit = false, bit_off = false;  // Bit: it is on in the card's file too; it was switched off on the way there
};

struct Bit {   // the list's line "bit", when it is about the running disc (mask 0: none)
    std::uint32_t at = 0, start = 0, length = 0, again = 0, too = 0;
    std::uint8_t mask = 0;
};

struct Names {
    std::vector<std::string> names;
    std::vector<Pattern> files;
    Pattern folder;
    int slots = 100, byte = -1, own = -1;  // own: which of `names` is the running disc's
    Bit bit;
    std::uint32_t language_at = 0;   // where a save has the bit, whichever disc runs (steam_format.hpp: the language it was made in)
    std::uint8_t language_mask = 0;
    std::vector<Moved> moved;
};

inline Names &all() {
    static Names n;
    return n;
}

inline bool pattern_of(const std::string &text, Pattern &out) {
    const std::size_t at = text.find("##");
    if (at == std::string::npos || text.size() >= kName) return false;
    out = {};
    std::memcpy(out.text, text.data(), text.size());
    out.at = at;
    return true;
}

// "SCES_504.90;1" and "BESCES-50490" without the region letters: SCES50490
inline std::string letters_and_digits(const std::string &text) {
    std::string out;
    for (const char c : text) {
        if (c == ';') break;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) out += c;
        else if (c >= 'a' && c <= 'z') out += static_cast<char>(c - 32);
    }
    return out;
}

// Reads the list. `program`: the file name of the disc's program (SCES_504.90). Returns what is wrong with the list, empty when it is good.
inline std::string read_list(const std::string &file, const std::string &program) {
    Names &n = all();
    n = {};
    std::ifstream in(os::path(file));
    if (!in) return "it cannot be read";
    const std::string disc = letters_and_digits(program);
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::string what, word;
        if (!(words >> what) || what[0] == '#') continue;
        if (what == "names") {
            while (words >> word) {
                if (word.size() < 5 || word.size() > 12) return "the name " + word + " is not one of a disc";
                n.names.push_back(word);
            }
        } else if (what == "folder") {
            if (!(words >> word) || !pattern_of(word, n.folder)) return "the line \"folder\" has no ##";
        } else if (what == "file") {
            Pattern p;
            if (!(words >> word) || !pattern_of(word, p)) return "a line \"file\" has no ##";
            n.files.push_back(p);
        } else if (what == "byte") {
            if (!(words >> n.byte) || n.byte < 0 || n.byte > 511) return "the line \"byte\" is not 0 to 511";
        } else if (what == "slots") {
            if (!(words >> n.slots) || n.slots < 1 || n.slots > 100) return "the line \"slots\" is not 1 to 100";
        } else if (what == "bit") {
            std::string at, mask, start, length, again, too;
            if (!(words >> word >> at >> mask >> start >> length >> again)) return "the line \"bit\" is not a disc and five numbers";
            const auto number = [](const std::string &t) { return static_cast<std::uint32_t>(std::strtoul(t.c_str(), nullptr, 0)); };
            Bit b{number(at), number(start), number(length), number(again), words >> too ? number(too) : 0, static_cast<std::uint8_t>(number(mask))};
            if (!b.mask || b.length < 8 || b.length > 0x100000 || b.start > 0x10000 || b.at < b.start || b.at >= b.start + b.length - 4 || b.again + 2 > b.start || b.too >= b.start || (b.too && b.too / 512 != b.again / 512)) return "the numbers of the line \"bit\" do not fit";
            n.language_at = b.at, n.language_mask = b.mask;
            if (letters_and_digits(word) == disc) n.bit = b;
        } else {
            return "the line \"" + what + "\" is not known";
        }
    }
    if (n.names.size() < 2 || !n.folder.text[0]) return "it has no names, or no folder";
    for (const std::string &name : n.names)
        if (name.size() + std::strlen(n.folder.text) >= kName) return "the name " + name + " is too long";
    for (std::size_t i = 0; i < n.names.size(); ++i)
        if (letters_and_digits(n.names[i].substr(2)) == disc) n.own = static_cast<int>(i);
    return {};
}

inline void with_slot(const Pattern &p, int slot, char *out) {  // out: kName bytes, the rest of them zero
    std::memcpy(out, p.text, kName);
    out[p.at] = static_cast<char>('0' + slot / 10), out[p.at + 1] = static_cast<char>('0' + slot % 10);
}

// From here to the end nothing is allocated but in to_game: to_file also runs after a crash.

inline std::uint32_t u32(const std::uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }

// a byte more in the check of a save: CRC-16 (0x1021) by a table the game made without its last word, which is 0
inline std::uint32_t crc_step(std::uint32_t crc, std::uint8_t byte) {
    const std::uint32_t index = (crc >> 8 & 0xFFu) ^ byte;
    std::uint32_t word = index == 255 ? 0 : index << 8;
    for (int i = 0; i < 8; ++i) word = (word & 0x8000u ? word << 1 ^ 0x1021u : word << 1) & 0xFFFFu;
    return (crc << 8 & 0xFFFFu) ^ word;
}

inline bool same_name(const std::uint8_t *entry, const char *name) { return std::strncmp(reinterpret_cast<const char *>(entry) + kNameAt, name, kName) == 0; }

inline void rename(std::uint8_t *entry, const char *name) {  // an entry of a folder has a page of its own
    std::memcpy(entry + kNameAt, name, kName);
    sio2::page_ecc(entry, entry + 512);
}

// The folders of a card image (16384 pages of 512 + 16 bytes, two pages a cluster), as mcman writes them.
struct Folders {
    std::uint8_t *data;
    std::uint32_t first = 0, root = 0;

    std::uint8_t *page(std::uint64_t n) const { return n < kPagesOnCard ? data + n * kPage : nullptr; }
    bool open(std::uint8_t *card, std::size_t size) {
        data = card;
        if (size != static_cast<std::size_t>(kPage) * kPagesOnCard || std::memcmp(card, "Sony PS2 Memory Card Format ", 28) != 0) return false;
        if (u32(card + 40) != (2u << 16 | 512u)) return false;  // pages of 512 bytes, two a cluster
        first = u32(card + 52), root = u32(card + 60);
        return first && first < kPagesOnCard / 2;
    }
    std::uint32_t word(std::uint64_t cluster, std::uint32_t index) const {
        const std::uint8_t *p = page(cluster * 2 + index / 128);
        return p ? u32(p + index % 128 * 4) : 0xFFFFFFFFu;
    }
    std::uint32_t next(std::uint32_t cluster) const {  // the file table: a list of lists of clusters; 0xFFFFFFFF: the last one
        if (cluster / 65536 >= 32) return 0xFFFFFFFFu;
        const std::uint32_t list = u32(data + 80 + cluster / 65536 * 4), table = word(list, cluster / 256 % 256), to = word(table, cluster % 256);
        return to == 0xFFFFFFFFu || !(to & 0x80000000u) ? 0xFFFFFFFFu : to & 0x7FFFFFFFu;
    }
    // f(entry) for each entry of the folder that starts at `cluster`, until it returns false
    template <class F> void each(std::uint32_t cluster, std::uint32_t count, F f) const {
        for (std::uint32_t i = 0; i < count && i < 1000; ++i) {
            if (i && i % 2 == 0 && (cluster = next(cluster)) == 0xFFFFFFFFu) return;
            std::uint8_t *entry = page((static_cast<std::uint64_t>(first) + cluster) * 2 + i % 2);
            if (!entry || !f(entry)) return;
        }
    }
    template <class F> void saves(F f) const {  // the folders on the card
        const std::uint8_t *top = page((static_cast<std::uint64_t>(first) + root) * 2);
        if (!top) return;
        each(root, u32(top + 4), [&](std::uint8_t *entry) { return (u32(entry) & 0x8020u) != 0x8020u || entry[kNameAt] == '.' || f(entry); });
    }
    // Bit on or off in the save that starts at `cluster`, and its check with it. False, and nothing touched: it is that way already, or the
    // save is not whole (its check does not fit, as the game would find too)
    bool turn_bit(std::uint32_t cluster, std::uint32_t size, bool on) const {
        const Bit &b = all().bit;
        const std::uint32_t end = b.start + b.length;
        if (!b.mask || size < end) return false;
        std::uint8_t *pages[3] = {}, *at = nullptr, *too = nullptr, *check[4] = {}, *again[2] = {};
        std::uint32_t is = 0xFFFF, turned = 0xFFFF, kept = 0;
        for (std::uint32_t i = 0; i < end; ++i) {
            if (i && i % 1024 == 0 && (cluster = next(cluster)) == 0xFFFFFFFFu) return false;
            std::uint8_t *const p = page((static_cast<std::uint64_t>(first) + cluster) * 2 + i % 1024 / 512);
            if (!p) return false;
            std::uint8_t *const here = p + i % 512;
            if (i == b.again || i == b.again + 1) again[i - b.again] = here, pages[2] = p;
            if (b.too && i == b.too && ((*here & b.mask) != 0) != on) too = here;   // (in the page of `again`)
            if (i < b.start) continue;
            std::uint8_t was = *here, now = was;
            if (i + 4 >= end) check[i + 4 - end] = here, pages[1] = p, kept |= static_cast<std::uint32_t>(was) << (i + 4 - end) * 8, was = now = 0;
            if (i == b.at) {
                if (((was & b.mask) != 0) == on) return false;
                at = here, pages[0] = p, now = static_cast<std::uint8_t>(on ? was | b.mask : was & ~b.mask);
            }
            is = crc_step(is, was), turned = crc_step(turned, now);
        }
        if ((is ^ 0xFFFFu) != kept || !at || static_cast<std::uint32_t>(*again[0] | *again[1] << 8) != kept) return false;
        *at = static_cast<std::uint8_t>(on ? *at | b.mask : *at & ~b.mask), turned ^= 0xFFFFu;
        if (too) *too = static_cast<std::uint8_t>(on ? *too | b.mask : *too & ~b.mask);
        for (int i = 0; i < 4; ++i) *check[i] = static_cast<std::uint8_t>(turned >> i * 8);
        for (int i = 0; i < 2; ++i) *again[i] = static_cast<std::uint8_t>(turned >> i * 8);
        // (the check's bytes lie in one page: where they are is a multiple of their size)
        for (std::uint8_t *p : pages) sio2::page_ecc(p, p + 512);
        return true;
    }
    // a save under another name: its folder, the file named as the folder, the files with the slot's number, and that number in icon.sys.
    // way: 0 the card as it is read, 1 on its way to the file, 2 back to the game
    void rename_save(std::uint8_t *folder, const char *from, const char *to, int from_slot, int to_slot, Moved &m, int way) const {
        rename(folder, to);
        each(u32(folder + 16), u32(folder + 4), [&](std::uint8_t *entry) {
            if ((u32(entry) & 0x8010u) != 0x8010u) return true;
            std::uint8_t *start = page((static_cast<std::uint64_t>(first) + u32(entry + 16)) * 2);  // of what is in the file
            if (same_name(entry, from)) {
                rename(entry, to);
                // the bit: on for the game; off again on the way to the file when it was off there, and the player has not switched it off since
                if (const std::uint32_t at = u32(entry + 16), size = u32(entry + 4); all().bit.mask) {
                    if (way == 0) m.had_bit = !turn_bit(at, size, true);
                    else if (way == 1) m.bit_off = !m.had_bit && turn_bit(at, size, false);
                    else if (m.bit_off) turn_bit(at, size, true);
                }
                if (start && all().byte >= 0 && from_slot != to_slot && start[all().byte] == from_slot) start[all().byte] = static_cast<std::uint8_t>(to_slot), sio2::page_ecc(start, start + 512);
                return true;
            }
            if (from_slot == to_slot) return true;
            for (const Pattern &p : all().files) {
                char old[kName], now[kName];
                with_slot(p, from_slot, old), with_slot(p, to_slot, now);
                if (same_name(entry, old)) return rename(entry, now), true;
                if (!same_name(entry, "icon.sys")) continue;
                const std::size_t length = std::strlen(old);
                if (!start || std::memcmp(start, "PS2D", 4) != 0) continue;
                for (std::size_t i = 0; i + length <= 512; ++i)
                    if (std::memcmp(start + i, old, length) == 0) std::memcpy(start + i, now, length);
                sio2::page_ecc(start, start + 512);
            }
            return true;
        });
    }
    void turn(Moved &m, bool to_game) const {
        std::uint8_t *found = nullptr;
        saves([&](std::uint8_t *entry) {
            if (same_name(entry, to_game ? m.was : m.now) && std::memcmp(entry + 8, m.made, 8) == 0) found = entry;
            return !found;
        });
        if (!found) return;
        if (to_game) rename_save(found, m.was, m.now, m.was_slot, m.now_slot, m, 2);
        else rename_save(found, m.now, m.was, m.now_slot, m.was_slot, m, 1);
    }
};

// The card as it is in its file -> as the game sees it. Once, when it is read; returns how many saves of other discs it has.
inline std::size_t to_game(std::uint8_t *card, std::size_t size) {
    Names &n = all();
    n.moved.clear();
    Folders c;
    if (n.own < 0 || !c.open(card, size)) return 0;
    struct Found {
        std::uint8_t *entry;
        std::size_t name;
        int slot;
    };
    std::vector<Found> others;
    std::vector<bool> used(static_cast<std::size_t>(n.slots));
    c.saves([&](std::uint8_t *entry) {
        for (std::size_t i = 0; i < n.names.size(); ++i)
            for (int slot = 0; slot < n.slots; ++slot) {
                char folder[kName], name[kName] = {};
                with_slot(n.folder, slot, folder);
                std::snprintf(name, sizeof name, "%s%s", n.names[i].c_str(), folder);
                if (!same_name(entry, name)) continue;
                if (static_cast<int>(i) == n.own) used[static_cast<std::size_t>(slot)] = true;
                else others.push_back({entry, i, slot});
                return true;
            }
        return true;
    });
    std::stable_sort(others.begin(), others.end(), [](const Found &a, const Found &b) { return a.name != b.name ? a.name < b.name : a.slot < b.slot; });
    // those whose number is free first, so that a save keeps its number whenever it can
    for (int pass = 0; pass < 2; ++pass)
        for (Found &o : others) {
            if (!o.entry || (pass == 0 && used[static_cast<std::size_t>(o.slot)])) continue;
            int slot = o.slot;
            if (pass == 1) {
                slot = static_cast<int>(std::find(used.begin(), used.end(), false) - used.begin());
                if (slot >= n.slots) return n.moved.size();  // no room in the game's list: the rest stay as they are, unseen
            }
            used[static_cast<std::size_t>(slot)] = true;
            Moved m;
            char folder[kName];
            m.was_slot = o.slot, m.now_slot = slot;
            with_slot(n.folder, m.was_slot, folder), std::snprintf(m.was, sizeof m.was, "%s%s", n.names[o.name].c_str(), folder);
            with_slot(n.folder, m.now_slot, folder), std::snprintf(m.now, sizeof m.now, "%s%s", n.names[static_cast<std::size_t>(n.own)].c_str(), folder);
            std::memcpy(m.made, o.entry + 8, 8);
            c.rename_save(o.entry, m.was, m.now, m.was_slot, m.now_slot, m, 0);
            n.moved.push_back(m);
            o.entry = nullptr;
        }
    return n.moved.size();
}

// The card as the game sees it -> as it goes to its file, and back (the same names again, whatever the game saved meanwhile).
inline void to_file(std::uint8_t *card, std::size_t size) {
    Folders c;
    if (all().moved.empty() || !c.open(card, size)) return;
    for (Moved &m : all().moved) c.turn(m, false);
}
inline void back_to_game(std::uint8_t *card, std::size_t size) {
    Folders c;
    if (all().moved.empty() || !c.open(card, size)) return;
    for (Moved &m : all().moved) c.turn(m, true);
}

}
