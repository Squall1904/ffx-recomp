// The saves of a game's Steam version: finds their folder, reads and writes them. What becomes of each save is decided in steam_format.hpp,
// and the memory card is changed in sio2.cpp (edit_card), so both sides are always whole files: a file is written beside the old one and
// then takes its place, and what is written over or removed was copied before: Steam's files, and the card, to
// "<card>.steam-backups/<date>/", where nothing is ever taken away. Steam's files are only ever written by an export.
#include "ps2/steam_saves.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "ps2/os.hpp"
#include "sio2.hpp"
#include "steam_format.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#endif

namespace ps2::steam {

namespace {

namespace fs = std::filesystem;
namespace saves = iop::saves;
namespace format = iop::saves::steam;

std::string lower(std::string s) {
    for (char &c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}
// The one entry of `dir` with that name, capitals or not (Windows does not tell them apart, and the game's two programs spell theirs
// differently: "SQUARE ENIX", "Square Enix")
fs::path child(const fs::path &dir, const std::string &name) {
    std::error_code error;
    if (fs::exists(dir / os::path(name), error)) return dir / os::path(name);
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error))
        if (lower(os::utf8(it->path().filename())) == lower(name)) return it->path();
    return {};
}
fs::path below(fs::path dir, const std::string &names) {  // "a/b/c", empty when one of them is not there
    for (std::size_t at = 0; at <= names.size() && !dir.empty();) {
        const std::size_t end = std::min(names.find('/', at), names.size());
        dir = child(dir, names.substr(at, end - at)), at = end + 1;
    }
    return dir;
}

std::time_t to_time(fs::file_time_type t) {  // (the clocks of files and of the system start at different times: by how long ago it was)
    const auto ago = std::chrono::duration_cast<std::chrono::milliseconds>(fs::file_time_type::clock::now() - t);
    return std::chrono::system_clock::to_time_t(std::chrono::round<std::chrono::seconds>(std::chrono::system_clock::now() - ago));
}
void set_time(const fs::path &file, std::time_t t) {
    if (t <= 946684800 || t > std::time(nullptr)) return;  // (before 2000 or yet to come: the console's clock was not set)
    const auto ago = std::chrono::system_clock::now() - std::chrono::system_clock::from_time_t(t);
    std::error_code error;
    fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::duration_cast<fs::file_time_type::duration>(ago), error);
}

bool read_file(const fs::path &file, std::vector<std::uint8_t> &data) {   // all of it, or false
    std::error_code error;
    const std::uintmax_t size = fs::file_size(file, error);
    std::ifstream in(file, std::ios::binary);
    if (error || !in || size > 0x1000000) return false;
    data.resize(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(size));
    return in.gcount() == static_cast<std::streamsize>(size);
}

std::vector<format::File> read_folder(const format::Rules &r, const fs::path &dir) {
    std::vector<format::File> out;
    for (int n = 0; n <= r.last; ++n) {
        const fs::path file = dir / format::steam_name(r, n);
        std::error_code error;
        const fs::file_status status = fs::status(file, error);
        if (status.type() == fs::file_type::not_found) continue;
        format::File f;
        f.number = n;
        if (status.type() == fs::file_type::directory) f.wrong = "it is a folder";
        else if (!read_file(file, f.data)) f.wrong = "it cannot be read", f.unread = true;   // (another program has it open, or it is only in the cloud)
        else f.wrong = format::wrong_with(r, f.data, true), f.changed = to_time(fs::last_write_time(file, error));
        out.push_back(std::move(f));
    }
    return out;
}

// The folder with the saves: the one the player chose, or below it. Only one that has the name the game gives it, or one of its saves in it: an
// export would else fill whatever folder was picked, the other game's of the Remaster for one. Empty: it is none
fs::path folder_in(const format::Rules &r, const fs::path &chosen) {
    std::error_code error;
    if (!fs::is_directory(chosen, error)) return {};
    std::string rest = r.home;
    for (;;) {
        if (const fs::path found = below(chosen, rest); !found.empty() && fs::is_directory(found, error)) return found;
        const std::size_t at = rest.find('/');
        if (at == std::string::npos) break;
        rest = rest.substr(at + 1);
    }
    const fs::path whole = fs::weakly_canonical(chosen, error);  // (without "." and a slash at its end)
    if (!error && lower(os::utf8(whole.filename())) == lower(rest)) return chosen;
    for (fs::directory_iterator it(chosen, error), end; !error && it != end; it.increment(error))
        if (std::error_code e; format::steam_number(r, os::utf8(it->path().filename())) >= 0 && it->is_regular_file(e)) return chosen;
    return {};
}
// Which folder it is, for the links on the card: the same for every way to write its name
std::uint64_t folder_mark(const fs::path &dir) {
    std::error_code error;
    const fs::path whole = fs::weakly_canonical(dir, error);
    std::string name = os::utf8(error ? dir : whole);
#ifdef _WIN32
    name = lower(name);
#endif
    const saves::Hash h = saves::sha256(reinterpret_cast<const std::uint8_t *>(name.data()), name.size());
    return saves::u32(h.data()) | static_cast<std::uint64_t>(saves::u32(h.data() + 4)) << 32;
}

std::string lists(format::Rules &r) {
    const std::string file = os::env("PS2_STEAM_SAVES");
    if (file.empty()) return "this game has no list for it (PS2_STEAM_SAVES)";
    const std::string wrong = format::read_rules(file, r);
    return wrong.empty() ? wrong : "the list " + file + ": " + wrong;
}

std::string find_folder(const format::Rules &r, const std::string &chosen, fs::path &out, Result &result) {
    if (!chosen.empty()) {
        out = folder_in(r, os::path(chosen));
        if (out.empty()) return result.why = Result::Why::wrong_folder, "the folder " + chosen + " is not there, or has no saves of the Steam version";
        return {};
    }
#ifdef _WIN32
    wchar_t documents[MAX_PATH] = {};   // (as the game asks for it)
    if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents) == S_OK) out = below(documents, r.home);
#endif
    if (out.empty()) return result.why = Result::Why::no_folder, "the Steam version's saves were not found on this PC (start it once, or say where they are)";
    return {};
}

std::string stamp() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", &local);
    return text;
}

// A folder of this moment for what is written over; nothing takes copies away from it
fs::path keep_folder(const fs::path &card) {
    fs::path folder = card.parent_path() / card.stem();
    folder += ".steam-backups";
    folder /= stamp();
    std::error_code error;
    const fs::path first = folder;
    for (int n = 2; fs::exists(folder, error) && n < 1000; ++n) folder = first, folder += "_" + std::to_string(n);
    return folder;
}

}

Result exchange(Way way, const Options &options) {
    using Why = Result::Why;
    static const char *const kWords[] = {"import", "export", "tidying"};
    Result result;
    format::Rules r;
    fs::path dir;
    if (result.error = lists(r); !result.error.empty()) return result.why = Why::other, result;
    if (result.error = find_folder(r, options.folder, dir, result); !result.error.empty()) return result;
    result.folder = os::utf8(dir);
    std::fprintf(stderr, "[steam] %s %s\n", way == Way::import ? "saves from" : way == Way::export_ ? "saves to" : "older copies here and on the card:", result.folder.c_str());
    const std::vector<format::File> files = read_folder(r, dir);
    const std::uint64_t mark = folder_mark(dir);
    const fs::path keep = keep_folder(os::path(options.card));
    std::string keep_card = way == Way::export_ ? std::string() : os::utf8(keep);
    format::Report report;
    // copies one of Steam's files before it is written over or removed; what went wrong
    const auto copy = [&](const std::string &name) -> std::string {
        const fs::path file = dir / name;
        std::error_code error;
        if (!fs::exists(fs::symlink_status(file, error))) return {};
        std::vector<std::uint8_t> now;
        if (!read_file(file, now)) return "no backup of it could be made: it cannot be read";
        fs::create_directories(keep, error);
        if (std::string why; !os::replace_file(os::utf8(keep / name), now.data(), now.size(), &why)) return "no backup of it could be made: " + why;   // (on the disk before the file changes)
        if (const fs::file_time_type changed = fs::last_write_time(file, error); !error) fs::last_write_time(keep / name, changed, error);
        return {};
    };
    const auto no_copy = [&](const std::string &name) {   // (the file is still what it was: no copy is needed, and no folder of none)
        std::error_code error;
        fs::remove(keep / name, error), fs::remove(keep, error);
    };
    const auto write = [&](const format::File &f) -> std::string {
        const std::string name = format::steam_name(r, f.number);
        std::string why = copy(name);
        if (why.empty() && !os::replace_file(os::utf8(dir / name), f.data.data(), f.data.size(), &why) && why.empty()) why = "it cannot be written";
        if (!why.empty()) return no_copy(name), why;
        set_time(dir / name, f.changed);  // (the Steam version lists its saves by it, the newest first)
        return {};
    };
    const auto remove = [&](const format::File &f) -> std::string {
        const std::string name = format::steam_name(r, f.number);
        std::string why = copy(name);
        std::error_code error;
        if (why.empty() && !fs::remove(dir / name, error)) why = "it cannot be removed";
        if (!why.empty()) no_copy(name);
        return why;
    };
    const auto edit = [&](saves::Bytes &card, std::string &why) {
        const saves::Names &names = saves::all();
        if (names.names.empty()) return why = "the list of the game's saves (PS2_SAVE_NAMES) is missing", false;
        saves::CardFiles c;
        const bool fresh = !c.open_card(card.data(), card.size());
        if (fresh) {
            // a new card: the game would format it when it first saves. One with something else on it is left alone
            if (std::any_of(card.begin(), card.end(), [](std::uint8_t v) { return v != 0xFF; })) return why = "the memory card is not formatted", false;
            if (way != Way::import) return false;
            saves::CardFiles::format(card, format::date_of(std::time(nullptr)));
            c.open_card(card.data(), card.size());
        }
        const saves::Bytes before = card;
        const std::vector<std::pair<std::string, saves::Hash>> was = c.contents();
        const bool good = way == Way::import    ? format::import(r, names, card, mark, files, options.newest, report)
                          : way == Way::export_ ? format::export_(r, names, card, mark, files, options.newest, write, report)
                                                : format::tidy(r, names, card, mark, files, remove, report);
        if (!good) return why = "the memory card could not be changed", false;
        // every other save on the card has to be what it was: whatever is wrong with a card, no save pays for another one
        std::vector<std::pair<std::string, saves::Hash>> is = c.contents();
        std::sort(is.begin(), is.end());
        for (const auto &file : was) {
            const std::string folder = file.first.substr(0, file.first.find('/'));
            if (file.first == folder + "/" + r.link || std::find(report.touched.begin(), report.touched.end(), folder) != report.touched.end()) continue;
            if (!std::binary_search(is.begin(), is.end(), file)) return why = "something is wrong with this memory card: " + file.first + " would not stay as it is", false;
        }
        if (way != Way::tidy) format::tidy(r, names, card, mark, read_folder(r, dir), {}, report);
        if (!report.moved() && report.touched.empty()) keep_card.clear();   // (only notes in the small files: no save changed)
        return card != before && (!fresh || report.moved() > 0);
    };
    if (saves::all().names.empty()) saves::read_list(os::env("PS2_SAVE_NAMES"), "");
    using iop::sio2::Edited;
    std::string why;
    const Edited done = iop::sio2::edit_card(options.card, edit, keep_card, why);
    if (done == Edited::failed && way == Way::export_ && report.moved() > 0) {
        // Steam's files are written: only the card's notes about them are not, and the next export or import makes them again
        std::fprintf(stderr, "[steam] note: the memory card does not know about it yet (%s)\n", why.c_str());
    } else if (done != Edited::done) {
        result.error = done == Edited::in_use ? "a game is running with the memory card " + options.card : done == Edited::bad_card ? "the memory card " + options.card + " was left as it is: " + why : why;
        result.why = done == Edited::in_use ? Why::in_use : done == Edited::bad_card ? Why::bad_card : Why::other;
    }
    if (way == Way::import && !result.error.empty()) report = {};   // (the card is what it was: none of it has happened)
    for (const std::string &line : report.lines) std::fprintf(stderr, "[steam] %s\n", line.c_str());
    result.added = report.added, result.updated = report.updated, result.same = report.same, result.kept_both = report.kept_both;
    result.older = report.older, result.damaged = report.damaged, result.full = report.full, result.failed = report.failed;
    result.copies = report.copies, result.unread = report.unread;
    if (std::error_code error; result.error.empty() && fs::exists(keep, error)) result.backup = os::utf8(keep);
    if (!result.error.empty()) std::fprintf(stderr, "[steam] the %s failed: %s\n", kWords[static_cast<int>(way)], result.error.c_str());
    if (!result.backup.empty()) std::fprintf(stderr, "[steam] what was there before is in %s\n", result.backup.c_str());
    if (way != Way::tidy)
        for (const std::string &copy : result.copies) std::fprintf(stderr, "[steam] an older copy: %s (--steam-tidy removes it)\n", copy.c_str());
    return result;
}

bool command_line(int argc, char **argv, int &exit_code) {
    int what = 0;  // 1 import, 2 export, 3 tidy, 4 find
    Options o;
    bool good = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto value = [&](std::string &to) { good = i + 1 < argc && *argv[i + 1]; if (good) to = argv[++i]; };   // (an empty folder would mean "any")
        if (i == 1) what = a == "--steam-import" ? 1 : a == "--steam-export" ? 2 : a == "--steam-tidy" ? 3 : a == "--steam-find" ? 4 : 0;
        else if (a == "--memcard") value(o.card);
        else if (a == "--steam-folder") value(o.folder);
        else if (a == "--newest") o.newest = true;
        else good = false;
        if (!what) return false;
        if (!good) break;
    }
    if (!what) return false;
    exit_code = 1;
    if (!good || (what != 4 && o.card.empty())) {
        std::fprintf(stderr, "usage: ps2run --steam-import|--steam-export|--steam-tidy --memcard <file> [--steam-folder <folder>] [--newest]\n"
                             "       ps2run --steam-find [--steam-folder <folder>]\n");
        return true;
    }
    if (what == 4) {
        format::Rules r;
        Result result;
        fs::path dir;
        std::string why = lists(r);
        if (why.empty()) why = find_folder(r, o.folder, dir, result);
        std::printf("%s\n", why.empty() ? os::utf8(dir).c_str() : why.c_str());
        return exit_code = why.empty() ? 0 : 1, true;
    }
    const Result result = exchange(what == 1 ? Way::import : what == 2 ? Way::export_ : Way::tidy, o);
    // for a program that started this one (the launcher): one line of numbers, then the older copies and the files that could not be read by
    // name. It has the words in its own languages
    std::printf("steam %s added %d updated %d same %d kept_both %d older %d damaged %d full %d failed %d copies %d why %d\n", result.error.empty() ? "done" : "failed", result.added, result.updated, result.same,
                result.kept_both, result.older, result.damaged, result.full, result.failed, static_cast<int>(result.copies.size()), static_cast<int>(result.why));
    for (const std::string &copy : result.copies) std::printf("copy %s\n", copy.c_str());
    for (const std::string &name : result.unread) std::printf("unread %s\n", name.c_str());
    if (!result.error.empty()) std::printf("error %s\n", result.error.c_str());
    std::fflush(stdout);
    exit_code = result.error.empty() && !result.failed && result.unread.empty() ? 0 : 1;
    return true;
}

}
