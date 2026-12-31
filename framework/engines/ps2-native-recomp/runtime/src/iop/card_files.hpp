#pragma once
// Files in and out of a memory card's image, without the console: reads a save's files, puts a file in a save, makes a save's folder, and
// makes an empty card. For saves that come from somewhere else than the game (steam_saves.hpp); the game itself goes through mcman.
//
// The card is laid out as mcman does it (scripts/mcformat.py says where each rule is from): clusters of two 512-byte pages, a table with
// a word for each cluster (bit 31: in use; the rest: the next cluster of the same file, all bits on: the last one), and folders that are
// files of 512-byte entries. Every page written gets its ECC. Nothing here is written to a file: the caller has the whole card in memory
// and puts it in its file in one step, or not at all.
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "save_names.hpp"
#include "sha256.hpp"

namespace ps2::iop::saves {

using Bytes = std::vector<std::uint8_t>;

struct Date {  // as an entry of a folder has it: the console's clock, which is Japan's (UTC + 9 hours)
    std::uint8_t raw[8] = {};
};

struct SaveFolder {
    std::string name;
    Date changed;              // of the file named as the folder, else of the folder
    std::uint8_t *entry = nullptr;
};

class CardFiles : public Folders {
public:
    static constexpr std::uint32_t kLast = 0xFFFFFFFFu, kUsed = 0x80000000u, kFree = 0x7FFFFFFFu, kCluster = 1024;
    static constexpr std::uint32_t kFolderMode = 0x8427, kFileMode = 0x8497, kThere = 0x8000;

    // false: not a formatted card
    bool open_card(std::uint8_t *card, std::size_t size) {
        if (!open(card, size)) return false;
        count_ = u32(card + 56);
        return count_ && first + count_ <= kPagesOnCard / 2 && root < count_ && u32(page((static_cast<std::uint64_t>(first) + root) * 2) + 4) >= 2;
    }

    // An empty card, as a console formats it
    static void format(Bytes &card, const Date &now) {
        card.assign(static_cast<std::size_t>(kPage) * kPagesOnCard, 0xFF);
        CardFiles c;
        c.data = card.data();
        constexpr std::uint32_t kLists = 8, kTable = 9, kTables = 32, kFirst = 41, kClusters = 8135, kBlocks = kPagesOnCard / 16;
        std::uint8_t *super = c.blank(0);
        std::memcpy(super, "Sony PS2 Memory Card Format 1.2.0.0", 35);
        put32(super + 40, 2u << 16 | 512u), put32(super + 44, 0xFF00u << 16 | 16u), put32(super + 48, kPagesOnCard / 2);
        put32(super + 52, kFirst), put32(super + 56, kClusters), put32(super + 60, 0), put32(super + 64, kBlocks - 1), put32(super + 68, kBlocks - 2);
        put32(super + 80, kLists);
        std::memset(super + 208, 0xFF, 128);
        super[336] = 2, super[337] = 0x2B;
        c.whole(super);
        for (std::uint32_t half = 0; half < 2; ++half) {
            std::uint8_t *p = c.blank(kLists * 2 + half);
            for (std::uint32_t i = 0; i < 128; ++i) put32(p + i * 4, half * 128 + i < kTables ? kTable + half * 128 + i : kLast);
            c.whole(p);
        }
        for (std::uint32_t n = 0; n < kTables * 2; ++n) {
            std::uint8_t *p = c.blank(kTable * 2 + n);
            for (std::uint32_t i = 0; i < 128; ++i) put32(p + i * 4, n * 128 + i == 0 || n * 128 + i >= kClusters ? kLast : kFree);
            c.whole(p);
        }
        c.first = kFirst, c.root = 0, c.count_ = kClusters;
        c.write_entry(c.page(kFirst * 2ull), kFolderMode, 2, 0, 0, now, ".");
        c.write_entry(c.page(kFirst * 2ull + 1), 0xA426, 0, 0, 0, now, "..");
    }

    std::vector<SaveFolder> folders() const {
        std::vector<SaveFolder> out;
        saves([&](std::uint8_t *entry) {
            SaveFolder f;
            f.name = name_of(entry), f.entry = entry;
            std::memcpy(f.changed.raw, entry + 24, 8);
            if (const std::uint8_t *file = find(entry, f.name)) std::memcpy(f.changed.raw, file + 24, 8);
            out.push_back(f);
            return true;
        });
        return out;
    }
    std::uint8_t *folder(const std::string &name) const {
        std::uint8_t *found = nullptr;
        saves([&](std::uint8_t *entry) { return !(same_name(entry, name.c_str()) && (found = entry)); });
        return found;
    }
    std::uint8_t *find(std::uint8_t *folder, const std::string &name) const {
        std::uint8_t *found = nullptr;
        each(u32(folder + 16), u32(folder + 4), [&](std::uint8_t *entry) {
            return !((u32(entry) & 0x8010u) == 0x8010u && same_name(entry, name.c_str()) && (found = entry));
        });
        return found;
    }
    // false: no such file, or its clusters end before it does
    bool read(std::uint8_t *folder, const std::string &name, Bytes &out) const {
        const std::uint8_t *entry = find(folder, name);
        if (!entry) return false;
        const std::uint32_t size = u32(entry + 4);
        std::uint32_t cluster = u32(entry + 16);
        if (size > count_ * kCluster) return false;
        out.resize(size);
        for (std::uint32_t at = 0; at < size; at += 512) {
            if (at && at % kCluster == 0) cluster = next(cluster);
            const std::uint8_t *p = cluster < count_ ? page((static_cast<std::uint64_t>(first) + cluster) * 2 + at % kCluster / 512) : nullptr;
            if (!p) return false;
            std::memcpy(out.data() + at, p, std::min<std::uint32_t>(512, size - at));
        }
        return true;
    }
    std::uint32_t free_clusters() const {
        std::uint32_t n = 0;
        for (std::uint32_t i = 0; i < count_; ++i) n += !(table(i) & kUsed);
        return n;
    }

    // How many clusters more a file takes in a folder than what is there under its name now
    std::uint32_t room_for(std::uint8_t *folder, const std::string &name, std::size_t size) const {
        const std::uint8_t *entry = folder ? find(folder, name) : nullptr;
        const std::uint32_t has = entry ? clusters(u32(entry + 4)) : 0, wants = clusters(size);
        return (wants > has ? wants - has : 0) + (folder && !entry && !unused(u32(folder + 16), u32(folder + 4)) && u32(folder + 4) % 2 == 0);  // (two entries of a folder in a cluster)
    }
    // ... and a new folder with two files in it: its own two clusters, and perhaps one of the card's folder
    std::uint32_t room_for_new(std::size_t one, std::size_t two) const {
        const std::uint8_t *top = page((static_cast<std::uint64_t>(first) + root) * 2);
        return clusters(one) + clusters(two) + 2 + (!unused(root, u32(top + 4)) && u32(top + 4) % 2 == 0);
    }

    // Puts a file in a save's folder, in the place of the one of that name when there is one. False: the card is full; it may then be
    // half changed, so the caller drops its copy.
    bool write(std::uint8_t *folder, const std::string &name, const Bytes &what, const Date &when) {
        std::uint8_t *entry = find(folder, name);
        Date made = when;
        if (entry) {
            std::memcpy(made.raw, entry + 8, 8);
            release(u32(entry + 16), u32(entry + 4));
        } else if (!(entry = new_entry(folder))) {
            return false;
        }
        std::uint32_t start = kLast;
        if (!take(what, start)) return false;
        write_entry(entry, kFileMode, static_cast<std::uint32_t>(what.size()), start, 0, when, name);
        std::memcpy(entry + 8, made.raw, 8), whole(entry);
        std::memcpy(folder + 24, when.raw, 8), whole(folder);
        return true;
    }
    // A new, empty folder for a save. nullptr: the card is full
    std::uint8_t *make_folder(const std::string &name, const Date &when) {
        std::uint8_t *top = page((static_cast<std::uint64_t>(first) + root) * 2);
        std::uint32_t place = u32(top + 4);
        const bool again = unused(root, place, &place) != nullptr;
        std::uint8_t *entry = grow(root, place);
        std::uint32_t start = kLast;
        if (!entry || !take(Bytes(kCluster, 0), start)) return nullptr;
        write_entry(entry, kFolderMode, 2, start, 0, when, name);
        if (!again) put32(top + 4, place + 1), whole(top);
        std::uint8_t *inside = page((static_cast<std::uint64_t>(first) + start) * 2);
        write_entry(inside, kFolderMode, 0, root, place, when, ".");
        write_entry(inside + kPage, kFolderMode, 0, 0, 0, when, "..");
        return entry;
    }

    // A save and all that is in its folder, as a console deletes it: the entries stay, marked as not there, the clusters are free
    bool remove_folder(const std::string &name) {
        std::uint8_t *entry = folder(name);
        if (!entry) return false;
        const std::uint32_t inside = u32(entry + 16), count = u32(entry + 4);
        each(inside, count, [&](std::uint8_t *file) {
            if ((u32(file) & 0x8010u) == 0x8010u) release(u32(file + 16), u32(file + 4)), put32(file, u32(file) & ~kThere), whole(file);
            return true;
        });
        release(inside, (count + 1) / 2 * kCluster);
        put32(entry, u32(entry) & ~kThere), whole(entry);
        return true;
    }
    // Every file of every save on the card, whoever made it: "<folder>/<file>" and what is in it. For the caller to see that only those changed
    // that should have. A file that cannot be read is there without its contents
    std::vector<std::pair<std::string, Hash>> contents() const {
        std::vector<std::pair<std::string, Hash>> out;
        saves([&](std::uint8_t *entry) {
            each(u32(entry + 16), u32(entry + 4), [&](std::uint8_t *file) {
                if ((u32(file) & 0x8010u) != 0x8010u) return true;
                Bytes b;
                const bool good = read(entry, name_of(file), b);
                out.emplace_back(name_of(entry) + "/" + name_of(file), good ? sha256(b.data(), b.size()) : Hash{});
                return true;
            });
            return true;
        });
        return out;
    }

private:
    std::uint32_t count_ = 0, from_ = 0;  // how many clusters files can have; where the last free one was found

    static std::uint32_t clusters(std::size_t size) { return static_cast<std::uint32_t>((size + kCluster - 1) / kCluster); }
    static void put32(std::uint8_t *p, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> i * 8);
    }
    static std::string name_of(const std::uint8_t *entry) {
        const char *text = reinterpret_cast<const char *>(entry) + kNameAt;
        return std::string(text, strnlen(text, kName));
    }
    static void whole(std::uint8_t *p) { sio2::page_ecc(p, p + 512); }
    std::uint8_t *blank(std::uint64_t n) const {
        std::uint8_t *p = page(n);
        return p ? static_cast<std::uint8_t *>(std::memset(p, 0, 512)) : nullptr;
    }
    static void write_entry(std::uint8_t *p, std::uint32_t mode, std::uint32_t length, std::uint32_t cluster, std::uint32_t place, const Date &when, const std::string &name) {
        std::memset(p, 0, 512);
        put32(p, mode), put32(p + 4, length), put32(p + 16, cluster), put32(p + 20, place);
        std::memcpy(p + 8, when.raw, 8), std::memcpy(p + 24, when.raw, 8), std::memcpy(p + kNameAt, name.data(), std::min<std::size_t>(name.size(), kName - 1));
        whole(p);
    }
    std::uint8_t *table_page(std::uint32_t cluster) const {  // the page of the table with that cluster's word
        const std::uint32_t list = cluster / 65536 < 32 ? u32(data + 80 + cluster / 65536 * 4) : 0;
        return list ? page(static_cast<std::uint64_t>(word(list, cluster / 256 % 256)) * 2 + cluster % 256 / 128) : nullptr;
    }
    std::uint32_t table(std::uint32_t cluster) const {
        const std::uint8_t *p = table_page(cluster);
        return p ? u32(p + cluster % 128 * 4) : kLast;
    }
    void set_table(std::uint32_t cluster, std::uint32_t v) {
        if (std::uint8_t *p = table_page(cluster)) put32(p + cluster % 128 * 4, v), whole(p);
    }
    void release(std::uint32_t cluster, std::uint32_t size) {
        for (std::uint32_t left = clusters(size); left && cluster < count_; --left) {
            const std::uint32_t after = next(cluster);
            set_table(cluster, kFree);
            cluster = after;
        }
    }
    bool take(const Bytes &what, std::uint32_t &start) {
        std::uint32_t before = kLast;
        for (std::size_t at = 0; at < what.size(); at += kCluster) {
            std::uint32_t c = 0;
            for (; c < count_ && table((from_ + c) % count_) & kUsed; ++c) {}
            if (c == count_) return false;
            c = from_ = (from_ + c) % count_;
            set_table(c, kLast);
            if (before == kLast) start = c;
            else set_table(before, kUsed | c);
            before = c;
            for (std::uint32_t half = 0; half < 2; ++half) {
                std::uint8_t *p = blank((static_cast<std::uint64_t>(first) + c) * 2 + half);
                if (!p) return false;
                if (const std::size_t from = at + half * 512; from < what.size()) std::memcpy(p, what.data() + from, std::min<std::size_t>(512, what.size() - from));
                whole(p);
            }
        }
        return true;
    }
    // the place of entry `n` of the folder that starts at `cluster`, with a cluster more when it has none yet
    std::uint8_t *grow(std::uint32_t cluster, std::uint32_t n) {
        for (std::uint32_t i = 0; i < n / 2; ++i) {
            std::uint32_t after = next(cluster);
            if (after == kLast) {
                if (i + 1 != n / 2 || !take(Bytes(kCluster, 0), after)) return nullptr;
                set_table(cluster, kUsed | after);
            }
            cluster = after;
        }
        return page((static_cast<std::uint64_t>(first) + cluster) * 2 + n % 2);
    }
    // An entry of a folder that is there but not in use (a file was deleted), and its number
    std::uint8_t *unused(std::uint32_t cluster, std::uint32_t count, std::uint32_t *number = nullptr) const {
        std::uint8_t *found = nullptr;
        std::uint32_t i = 0;
        each(cluster, count, [&](std::uint8_t *entry) {
            if (i >= 2 && !(u32(entry) & kThere)) return found = entry, number ? void(*number = i) : void(), false;
            return ++i, true;
        });
        return found;
    }
    std::uint8_t *new_entry(std::uint8_t *folder) {
        const std::uint32_t n = u32(folder + 4);
        if (std::uint8_t *again = unused(u32(folder + 16), n)) return again;
        std::uint8_t *entry = grow(u32(folder + 16), n);
        if (entry) put32(folder + 4, n + 1), whole(folder);
        return entry;
    }
};

}
