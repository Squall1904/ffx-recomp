#pragma once
// The saves of a game's Steam version on this program's memory card, and the other way round, while no game runs (runtime/src/iop/steam_saves.cpp).
#include <string>
#include <vector>

namespace ps2::steam {

enum class Way {
    import, export_,  // from Steam to the card; from the card to Steam
    tidy              // removes the older copies on both sides: earlier states of a save that stays, which nobody played on
};

struct Options {
    std::string card;     // the memory card's file
    std::string folder;   // where Steam's files are; empty: where the game itself puts them
    bool newest = false;  // a save played on both sides since: the one saved last takes the other's place (else both are kept)
};

struct Result {
    std::string error;    // empty: it worked, also when there was nothing to do
    enum class Why {
        none,
        no_folder,     // Steam's saves were not found
        wrong_folder,  // the folder that was named has none of them
        in_use,        // a game is running with the memory card
        bad_card,      // the memory card's file is damaged or no card; it was left as it is
        other
    } why = Why::none;
    int added = 0, updated = 0, same = 0, kept_both = 0, older = 0, damaged = 0, full = 0, failed = 0;
    std::vector<std::string> copies;  // the older copies tidy would remove, after tidy the ones it did, with the time played: "ffx_006 2:15", or
                                      // "card 3 2:15" with the file's number as the game shows it
    std::vector<std::string> unread;  // Steam's files that could not be read just now; nothing was done with them
    std::string folder;   // of Steam's files
    std::string backup;   // where what was there went: Steam's files that were written over or removed, and the card from before an import or a removal
};

// What is done to each save goes to stderr, a line each
Result exchange(Way way, const Options &options);
// The program's command line for it, for the launcher: --steam-import, --steam-export or --steam-tidy, with --memcard <file> [--steam-folder
// <folder>] [--newest]; or --steam-find [--steam-folder <folder>]: whether Steam's saves are there. False: it is about something else
bool command_line(int argc, char **argv, int &exit_code);

}
