// FFX Recomp launcher: a window with the settings of the quick menu (F1), Play and Compile again. The release carries no game code: before
// the first Play (and after an update, or on Compile again) it builds the game for this PC from the player's disc (build_game.inc: the
// translator, the compiler in compiler\, then the programs the game loads from the disc compiled beforehand), showing the progress, and
// then starts recompdata\build\ps2run.exe with no console window. Everything it and the game write is in recompdata (Recomp Launcher's
// {data}): savefiles (memory card, keys.ini, save states, logs), launcher.ini, build, cache.
// Recomp Launcher: "--prepare --game=<disc> --data <folder>" builds with no window ("progress" lines on stdout), "--play --game=<disc>
// --data <folder>" starts the game at once with the saved settings (no window of its own) and returns the game's exit code.
// Built with llvm-mingw: clang++ -O2 -municode -mwindows -static launcher.cpp launcher_res.o -lgdiplus -lole32 -luuid -lshell32 -lwinhttp -o "FFX Recomp.exe"
// -DFFX_PAL builds the one for the European disc (SCES_504.90): it adds the 50 / 60 Hz choice (--ntsc).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <cwctype>
#include <algorithm>
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <winhttp.h>
#include <shellapi.h>
#include <shobjidl.h>
using std::max;
using std::min;
#include <gdiplus.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <cctype>
#include <cmath>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <ctime>
#include <dxgi.h>

namespace gp = Gdiplus;

// the language of the window: English or Portuguese (the flags at the top right; launcher.ini "language", else English)
// The launcher's language (2026-12-20: five): 0 English (the default, framework.md 4), 1 Portuguese, 2 French, 3 Spanish, 4 German.
// T(en, pt) picks the text; French, Spanish, German and Italian (21/12) come from launcher_lang.inc by the English (the English when it is not there).
static int g_lang = 0;
static const int kLangCount = 7;   // 21/12: Italian; 27/12: Japanese
static bool g_pt = false;   // g_lang == 1 (kept in step by set_lang)
struct LangText { const wchar_t *en, *fr, *es, *de, *it, *ja; };
static const LangText kLangTexts[] = {
#include "launcher_lang.inc"
};
static const wchar_t *T(const wchar_t *en, const wchar_t *pt) {
    if (g_lang == 0) return en;
    if (g_lang == 1) return pt;
    static std::map<std::wstring, const LangText *> table;
    if (table.empty())
        for (const LangText &t : kLangTexts) table[t.en] = &t;
    const auto at = table.find(en);
    if (at == table.end()) return en;
    const wchar_t *s = g_lang == 2 ? at->second->fr : g_lang == 3 ? at->second->es : g_lang == 4 ? at->second->de : g_lang == 5 ? at->second->it : at->second->ja;
    return s && *s ? s : en;
}
static bool g_lang_open = false;   // the language list is open (top right)
// the question before Play when the card chosen by hand is the one inside the processor and this PC has a dedicated one (23/12):
// drawn by the launcher over everything (chosen_card_ok), 3 buttons: play on it, the dedicated card (Graphics card back to Auto) and
// play, back; g_card_pick is the one in focus (the keys), the dedicated card at first
static bool g_card_ask = false;
static int g_ask60 = -1;      // the same window asks about 60 FPS: the highest resolution that keeps up with them (0: none does; -1: not asked)
static int g_ask60_now = 0;   // ... the resolution in use
static double g_ask60_ms = 0; // ... and what a heavy picture takes there
static int g_ask_all = 0;           // ... or about making something now, all of it: 1 the HD scenery, 2 the HD films (start_making). The answers: 0 make it, 1 delete what is made, 2 back
static int g_scenery_run = 0;       // the window with the progress bar is that one's (1, 2)
static int g_scenery_test = -1;     // (tests) no message boxes: how it ended
static int g_card_pick = 1;
static std::wstring g_card_weak, g_card_strong;
static void set_lang(int l) { g_lang = (l % kLangCount + kLangCount) % kLangCount; g_pt = g_lang == 1; }
static const char *lang_code(int l) { static const char *const k[] = {"en", "pt", "fr", "es", "de", "it", "ja"}; return k[(l % kLangCount + kLangCount) % kLangCount]; }
static const wchar_t *lang_name(int l) { static const wchar_t *const k[] = {L"English", L"Portugu\u00eas", L"Fran\u00e7ais", L"Espa\u00f1ol", L"Deutsch", L"Italiano", L"\u65e5\u672c\u8a9e"}; return k[(l % kLangCount + kLangCount) % kLangCount]; }
static int lang_of(std::string v) {
    for (char &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char *const codes[] = {"en", "pt", "fr", "es", "de", "it", "ja"};
    for (int l = 0; l < kLangCount; ++l) if (v.rfind(codes[l], 0) == 0) return l;
    if (v.rfind("english", 0) == 0) return 0;
    if (v.rfind("portugu", 0) == 0) return 1;
    if (v.rfind("fren", 0) == 0 || v.rfind("fran", 0) == 0) return 2;
    if (v.rfind("span", 0) == 0 || v.rfind("espa", 0) == 0) return 3;
    if (v.rfind("germ", 0) == 0 || v.rfind("deut", 0) == 0) return 4;
    if (v.rfind("ital", 0) == 0) return 5;
    if (v.rfind("japa", 0) == 0) return 6;
    return -1;
}

// The discs this program works with: the program the disc's SYSTEM.CNF boots, and the folder of sdk\game with its entry points and
// patched instructions ("" is sdk\game itself).
struct Disc { const char *program; const wchar_t *sdk; const wchar_t *assets = L""; bool ntsc = false; };
static bool ntsc_disc();   // the disc in use is a 60 Hz one (disc_of, below)
#ifdef FFX_PAL
// The five European discs (2026-12-22): the same game, menus and subtitles in one language each (the voices are English on all of
// them). The French and Italian programs are the English one but for one word of data; the German and Spanish ones have 16 more
// instructions (2 at 0x1CEAE8 and 14 at 0x2F7FC0, English addresses), so their entry points and patched instructions are moved to
// match (sdk\game\de-es, made by scripts/shift_addresses.py). Their data and memory are where the English ones are.
// The Japanese International disc (2026-12-27) is the same game too, in Japanese or English (chosen in it), at 60 Hz. Its program has everything in other places: it brings its own
// entry points, patched instructions and vector programs (sdk\game\international), and its own rules of where the game keeps things (assets\international).
static const Disc kDiscs[] = {{"SCES_504.90", L""}, {"SCES_504.91", L""}, {"SCES_504.92", L"\\de-es"}, {"SCES_504.93", L""}, {"SCES_504.94", L"\\de-es"},
                              {"SLPS_250.88", L"\\international", L"international\\", true}};
static const wchar_t *edition() {
    if (ntsc_disc())
        return T(L"Japanese International edition (NTSC)  ·  Dark Aeons, Penance, Expert Sphere Grid",
                 L"Edição japonesa International (NTSC)  ·  Dark Aeons, Penance, Expert Sphere Grid");
    return T(L"European edition (PAL)  ·  International content: Dark Aeons, Penance, Expert Sphere Grid",
             L"Edição europeia (PAL)  ·  conteúdo da versão International: Dark Aeons, Penance, Expert Sphere Grid");
}
static const wchar_t *kWrongDisc = L"Final Fantasy X (Europe, SCES-50490 to SCES-50494; Japan International, SLPS-25088)";
#else
static const Disc kDiscs[] = {{"SLUS_203.12", L""}};
static const wchar_t *edition() { return T(L"North American edition (NTSC)", L"Edição norte-americana (NTSC)"); }
static const wchar_t *kWrongDisc = L"Final Fantasy X (USA, SLUS-20312)";
#endif

static std::wstring g_dir;      // the folder of this program
static std::wstring g_disc;     // the disc file name in games\ffx
static std::wstring g_iso;      // a disc image chosen elsewhere (launcher.ini "iso = <path>"), empty: the one in games\ffx
// the --disc argument: the chosen image, or the one found in games\ffx
static std::wstring disc_arg() { return g_iso.empty() ? g_dir + L"\\games\\ffx\\" + g_disc : g_iso; }

static std::wstring folder_of_this() {
    wchar_t buffer[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(sizeof buffer / sizeof buffer[0]));
    std::wstring path(buffer, n);
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}
static bool exists(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// ---- the disc: any .iso in games\ffx whose SYSTEM.CNF boots the version this program was made from
static bool read_at(HANDLE f, unsigned long long offset, void *out, DWORD bytes) {
    LARGE_INTEGER at;
    at.QuadPart = static_cast<LONGLONG>(offset);
    DWORD got = 0;
    return SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, out, bytes, &got, nullptr) && got == bytes;
}
static unsigned le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<unsigned>(p[3]) << 24); }

static std::string boot_line(const std::wstring &path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    std::string result;
    unsigned char pvd[2048];
    if (read_at(f, 16ull * 2048, pvd, sizeof pvd) && pvd[0] == 1 && std::memcmp(pvd + 1, "CD001", 5) == 0) {
        const unsigned root = le32(pvd + 156 + 2), root_bytes = le32(pvd + 156 + 10);
        if (root_bytes && root_bytes <= 64 * 2048) {
            std::vector<unsigned char> dir(root_bytes);
            if (read_at(f, static_cast<unsigned long long>(root) * 2048, dir.data(), root_bytes)) {
                for (unsigned at = 0; at < root_bytes;) {
                    const unsigned len = dir[at];
                    if (len == 0) { at = (at / 2048 + 1) * 2048; continue; }
                    if (at + len > root_bytes || len < 34) break;
                    std::string name(reinterpret_cast<const char *>(&dir[at + 33]), dir[at + 32]);
                    for (char &c : name) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
                    if (name.rfind("SYSTEM.CNF", 0) == 0) {
                        const unsigned lba = le32(&dir[at + 2]), size = le32(&dir[at + 10]);
                        std::vector<char> text(size < 4096 ? size : 4096);
                        if (!text.empty() && read_at(f, static_cast<unsigned long long>(lba) * 2048, text.data(), static_cast<DWORD>(text.size())))
                            result.assign(text.begin(), text.end());
                        break;
                    }
                    at += len;
                }
            }
        }
    }
    CloseHandle(f);
    return result;
}
static const Disc *disc_of(const std::wstring &path) {
    const std::string boot = boot_line(path);
    for (const Disc &d : kDiscs)
        if (boot.find(d.program) != std::string::npos) return &d;
    return nullptr;
}
static bool right_disc(const std::wstring &path) { return disc_of(path) != nullptr; }
// The one in use, nullptr before there is one (read once for each path: the window is drawn many times)
static const Disc *the_disc() {
    static std::wstring of;
    static const Disc *disc = nullptr;
    const std::wstring now = g_iso.empty() && g_disc.empty() ? std::wstring() : disc_arg();
    if (now != of) of = now, disc = now.empty() ? nullptr : disc_of(now);
    return disc;
}
static bool ntsc_disc() { const Disc *d = the_disc(); return d && d->ntsc; }
// A file of rules about the game's memory: assets\<folder>\<file>, or the one of a disc that has everything elsewhere
static std::wstring rules_file(const wchar_t *folder, const wchar_t *file) {
    const Disc *d = the_disc();
    return g_dir + L"\\assets\\" + (d && *d->assets ? std::wstring(d->assets) : std::wstring(folder) + L"\\") + file;
}

static std::wstring find_disc(std::wstring &others) {
    const std::wstring folder = g_dir + L"\\games\\ffx\\";
    if (exists(folder + L"disc.iso") && right_disc(folder + L"disc.iso")) return L"disc.iso";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"*.iso").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring found;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring name = fd.cFileName;
        if (found.empty() && right_disc(folder + name)) found = name;
        else others += L"\n  " + name;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

// ---- settings: keys.ini lines (what the game reads; the quick menu writes the same ones) and launcher.ini (the refresh rate)
// the defaults are the quick menu's "Default settings" (window.cpp): sharp, SMAA, stretched to the window, resolution by screen, sharpest text, full screen;
// and 50 Hz (the European game's own refresh)
struct Settings {
    int look = 2;        // 0 crisp, 1 soft, 2 sharp
    int aa = 4;          // 0 off, 1 edges (FXAA), 2 temporal, 3 edges + temporal, 4 SMAA (the default), 5 SMAA + temporal
    int shape = 1;       // 0 4:3, 1 16:9 and 2 16:10 (drawn wider: patches/widescreen.toggles, assets/widescreen), 3 stretch
    int res = 0;         // the Resolution row: 0 Auto (by the screen), 1 to 4 = 1x to 4x (keys.ini "scale = auto" or the number)
    int text = 2;        // 0 soft, 1 sharp, 2 sharpest
    bool fullscreen = true;
    bool refresh_note = true;  // the game's note at the start on a 60 Hz screen with the game at 50 Hz (keys.ini "refresh_note"; Advanced)
    bool fps = false;    // the speed box in the game's corner (keys.ini "fps"; the quick menu's "Show FPS")
    bool vram = false;   // the video memory line in the game's corner (keys.ini "vram"; the quick menu's "Show VRAM"; 21/12)
    int vsync = 0;       // whole pictures only on the screen (keys.ini "vsync"; the quick menu's "V-Sync"): 0 auto (where the card does it without making the game wait, gpu.cpp choose_present_mode), 1 on, 2 off
    bool hd = false;     // the painted scenery made HD on this PC (keys.ini "hd_scenery"; gpu.cpp init_made), at 2x and up
    bool hd_auto = true; // ... as the graphics card asks (keys.ini "auto"): on, but off with integrated graphics; false once it was switched by hand
    bool detail = true;  // texture detail (on by default since 22/12): the last step brings out the textures' own detail (keys.ini "detail"; blit.wgsl detail_look)
    int distant = 0;     // distant textures: 0 normal, 1 smooth (keys.ini "distant_textures"; gs.wgsl MIN_FILTER, four reads of a texture seen small)
    bool world_hd = false;  // the textures of the 3D world made HD on this PC while playing (keys.ini "hd_world")
    bool film_hd = false; // the films through the network of the HD scenery (keys.ini "film_hd")
    int letters = 0;           // the game's letters and numbers (keys.ini "hd_letters"; gpu.cpp load_letters): 0 the game's own, 1 drawn again, 2 the narrower ones of 1.0.13
    bool letters_auto = true;  // ... with any of the HD options (keys.ini "auto"; letters_by_hd); false once it was switched by hand
    bool fps60 = false;  // the pictures in between, up to 60 a second (keys.ini "fps60"; the quick menu's "60 FPS")
    int rate = 0;        // what the Frame rate row shows (0: 50 Hz, 1: 60 FPS, 2: 60 Hz), from the two above and below, which are the ones written
    bool hz60 = false;   // the European disc only: 60 Hz (--ntsc); the default is 50 Hz (--pal), the original PAL speed
    int api = 0;         // 0 Vulkan, 1 Direct3D 12 (PS2_GPU_BACKEND)
    int volume = 10;     // the game's sound, in tens of percent (keys.ini "volume", 0..100): 10 = 100%
    int icons = 0;       // the button icons in the game's prompts (keys.ini "icons"): 0 auto (what is being played with), 1 PlayStation, 2 Xbox, 3 Nintendo, 4 the keyboard's keys
    bool nintendo = true;  // with a Nintendo controller A, at the right, confirms, as in the game's Switch version (keys.ini "nintendo_layout"); off: B, at the bottom
    bool film_skip = false;    // films can be skipped (keys.ini "film_skip"; host flag 2, which the game's window reads: options.txt)
    bool bonus_en = false;     // with the Japanese voices, the scenes that only have English ones (the Dark Aeons) are heard in English (keys.ini "english_bonus"; Discs; F1): the user's request, 27/12
    int voices = 0;            // the voices: 0 English, 1 Japanese, those of the first Japanese disc (keys.ini "japanese_voices"; the quick menu's Game options; Discs)
    bool ja_text = false;      // the International disc was chosen for its Japanese texts: a new game's first questions are in Japanese (launcher.ini "text")
    bool albhed_text = false;  // Al Bhed subtitles translated (keys.ini "albhed_subtitles"; host flag 1, patches/widescreen.toggles: shown only, the save keeps its primers)
    bool mods = false;   // the mods of the folder "mods" (keys.ini "mods"; the quick menu's "Mods"; mods.inc)
    bool no_battles = false;   // no random battles, as with the game's own No Encounters (keys.ini "no_random_battles"; the rule "noenc" of cheats.txt; R3 switches it while playing): the achievements stay normal
    int cheats = 0;      // the Cheats switched on, one bit each (kCheats; keys.ini "cheat_<name> = on"; the game gets them in PS2_CHEATS)
    bool update_check = true;  // once a day, a look on GitHub for a newer version (launcher.ini "update_check"; Advanced)
    bool deck = false;   // the Steam Deck preset is the one chosen (keys.ini "preset = deck"): Light's resolution, edges and text, and the rest as the Deck can take it (deck_rest)
    int steam_newest = 0;  // a save played on both here and in the Steam version: 0 both are kept, 1 the newest (launcher.ini "steam_newest"; steam.inc)
    int gpu = 0;         // the graphics card: 0 auto (the fastest), else cards()[gpu - 1] (keys.ini "gpu" = its name; Advanced, 21/12)
};
// The Cheats section (2026-12-18; from 19/12 also in the quick menu's Game options, assets\cheats\options.txt): names as in assets\cheats\cheats.txt
struct CheatInfo { const char *name; const wchar_t *en; const wchar_t *pt; };
static const CheatInfo kCheats[] = {
    {"ap2", L"Double AP", L"AP a dobrar"},
    {"apshare", L"AP for the whole party", L"AP para toda a equipa"},
    {"gil2", L"Double gil", L"Gil a dobrar"},
    {"bolts", L"Lightning dodged by itself", L"Raios evitados automaticamente"},
    {"butterflies", L"Butterfly hunt without a time limit", L"Borboletas sem limite de tempo"},
    {"chocobo", L"Chocobo training: nothing hits you", L"Treino do chocobo: nada te acerta"},
};
static const int kCheatCount = 6;   // (all the Al Bhed Primers, up to 1.0.12: gone, "Al Bhed subtitles translated" does it without touching the save or the achievements)
static std::wstring g_textures;  // the folder of an HD texture pack (its textures_index.tsv), empty: none (PS2_TEX_OVERRIDE_DIR)
static const int kScales[] = {1, 2, 3, 4};  // (6x is gone: the battle's entry stuttered there)
static const int kScaleCount = 4;
static Settings g_set;
// What the drawing of the window reads (launcher.ini, gpu_profile.txt, the screen, whether the game is built) is kept for a second, or until something is written: the mouse has it drawn many times in one.
// Outside a drawing it is always read anew.
static bool g_drawing = false;
static int g_files = 0;   // goes up with everything written here
template <class T> struct Kept {
    T value{};
    ULONGLONG at = 0;
    int files = -1;
    template <class Read> const T &get(Read read) {
        if (!g_drawing || files != g_files || GetTickCount64() - at > 1000) value = read(), at = GetTickCount64(), files = g_files;
        return value;
    }
};
// keys.ini says "scale = auto" (or has no scale line): the game picks the resolution by the screen, lowers it to 2x on a graphics chip
// inside the processor and lowers it again when the card does not keep up (window.cpp auto_lower). Since 21/12 "Auto (3x)" is the first
// choice of the Resolution row (before, a resolution picked once could not be put back to Auto: Tiago, 21/12).
// The resolution chosen by default for the screen (its height in pixels, the main display): up to 900 lines 2x (832), up to 1200 lines
// 3x (1248, a 1080p screen), above that 4x (1664). Drawing more lines than the screen shows costs the graphics card and only smooths the
// edges a little more: a step more for cards of 8 GB and up (26/12), which have the power.
static int screen_lines() {   // 0: not known
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) || dm.dmPelsHeight == 0) return 0;
    wchar_t t[16];   // FFX_SCREEN_LINES=<lines> (tests): a screen of that height, e.g. 800 as the Steam Deck's
    if (GetEnvironmentVariableW(L"FFX_SCREEN_LINES", t, 16)) dm.dmPelsHeight = static_cast<DWORD>(std::max(1, _wtoi(t)));
    return static_cast<int>(dm.dmPelsHeight);
}
static bool strong_card();   // a card with power to spare takes a step more than the screen needs: a strong PC with a 1080p screen gets the Quality preset too
static int scale_for(int lines) { return lines <= 0 ? 3 : std::min((lines <= 900 ? 1 : lines <= 1200 ? 2 : 3) + (strong_card() ? 1 : 0), 3); }
static int screen_scale() { return scale_for(screen_lines()); }
// the resolution the settings give, as an index in kScales (Auto: by the screen)
static bool processor_graphics();   // the game will draw on integrated graphics (below, with the list of cards)
static bool on_deck();              // ... on a Steam Deck's
static int card_scale();            // the highest resolution Auto gives on the card the game will use
static int kept_scale();            // ... and the one the preset of this PC goes by: a step taken only to leave room for the heavy moments takes nothing else away
// The wide picture for this screen: 16:10 on one that is not as wide as 16:9 (many laptops), and always on a Steam Deck (its own screen, though it may be on a television now); else 16:9. The game does the
// same (window.cpp default_shape). FFX_SCREEN_SHAPE=<width>x<height> (tests): a screen of that shape
static int own_shape() {
    static Kept<int> k;
    return k.get([] {
        DEVMODEW dm{};
        dm.dmSize = sizeof dm;
        unsigned w = 0, h = 0;
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) w = dm.dmPelsWidth, h = dm.dmPelsHeight;
        wchar_t t[32];
        if (GetEnvironmentVariableW(L"FFX_SCREEN_SHAPE", t, 32)) std::swscanf(t, L"%ux%u", &w, &h);
        return on_deck() || (h && w * 100 < h * 169) ? 2 : 1;
    });
}
static bool hd_by_card() { return !processor_graphics() || on_deck(); }   // HD scenery on "auto": on, but not on integrated graphics; a Deck's is fast enough to make it (the game does the same, gpu.cpp init_made)
// what Auto gives: by the screen and the card (the game does the same, window.cpp auto_scale; the card's part comes from here, PS2_SCALE_CARD)
static int auto_scale() { static Kept<int> k; return k.get([] { return std::min(screen_scale(), card_scale()); }); }
static int scale_index() { return g_set.res >= 1 && g_set.res <= kScaleCount ? g_set.res - 1 : auto_scale(); }
// ---- presets (2026-12-20, after VODKA's launcher; with the HD options since 26/12, the user's request): resolution, anti-aliasing, look, text, texture detail, distant textures and the HD options at once;
// "Custom" when they match none. Each step up adds something: Light for graphics inside the processor and small cards (2x + FXAA, cheaper than SMAA, sharp text), Balanced for the other cards (3x + SMAA, HD
// scenery), Quality for a fast card and a large screen (4x, everything HD, and 60 FPS: "on, on a strong PC", the user, 26/12). The first time, and until something is changed, the one for this PC (pc_preset).
// The same ones in the quick menu (window.cpp presets).
// Steam Deck (the user's request, 25/12): everything the Deck can take without giving anything up, and nothing else: Light's four, HD scenery on (its card makes it, and it stays on the disk), and off what it
// cannot keep up with (HD 3D world, HD films made while they play, 60 FPS). Every new option gets its value here too.
struct Preset { int scale, aa, look, text; bool hd, world, film; int distant; bool fps60; };   // scale: index in kScales; aa, look, text, distant as in Settings
static const Preset kPresets[4] = {{1, 1, 2, 1, false, false, false, 0, false}, {2, 4, 2, 2, true, false, false, 0, false}, {3, 4, 2, 2, true, true, true, 1, true}, {1, 1, 2, 1, true, false, false, 0, false}};
static const int kPresetDeck = 3, kPresetCustom = 4;
static int pc_preset() {   // the one for this PC's screen and card
    static Kept<int> k;
    return on_deck() ? kPresetDeck : k.get([] { return std::clamp(std::min(screen_scale(), kept_scale()) - 1, 0, 2); });
}
static const wchar_t *preset_text(int p) {   // its name, this PC's own one with the resolution that Auto gives (Quality on a card that 4x leaves without room says 3x)
    static std::wstring s[3];
    const wchar_t *const t = p == 0 ? T(L"Light (2x)", L"Leve (2x)") : p == 1 ? T(L"Balanced (3x)", L"Equilibrado (3x)") : p == 2 ? T(L"Quality (4x)", L"Qualidade (4x)") : L"Steam Deck";
    if (p < 0 || p > 2 || p != pc_preset() || auto_scale() == kPresets[p].scale) return t;
    const std::wstring was = std::to_wstring(kScales[kPresets[p].scale]) + L"x";
    s[p] = t;
    if (const size_t at = s[p].find(was); at != std::wstring::npos) s[p].replace(at, was.size(), std::to_wstring(kScales[auto_scale()]) + L"x");
    return s[p].c_str();
}
// What this PC does not keep up with is left out of its preset, and the rest of it stays (the user's rule, 26/12: a strong PC has everything on): 60 FPS (the game says so in auto_60fps.txt) and the HD 3D world
// (the game measures the card, and only a fast one can). g_without_*: what it went without when it was written (launcher.ini "preset_without"), only while the settings are read.
static bool no_60();
static bool no_world();
static bool g_without_60 = false, g_without_world = false;
static bool preset_edges(int p) { return g_set.aa == kPresets[p].aa && g_set.look == kPresets[p].look && g_set.text == kPresets[p].text; }
static bool preset_rest(int p) {   // (a Deck has no HD 3D world and no HD films: all_rows)
    const Preset &k = kPresets[p];
    return g_set.hd == k.hd && (g_set.world_hd == (k.world && !on_deck()) || (k.world && !g_set.world_hd && (g_without_world || no_world()))) && g_set.film_hd == (k.film && !on_deck()) &&
           g_set.distant == k.distant && g_set.detail && (g_set.fps60 == k.fps60 || (k.fps60 && (g_without_60 || no_60())));
}
static bool preset_fits(int p) {
    if (p == kPresetDeck && (!g_set.deck || g_set.hz60)) return false;
    return (scale_index() == kPresets[p].scale || (g_set.res == 0 && p == pc_preset())) && preset_edges(p) && preset_rest(p);
}
static int current_preset() {
    for (const int p : {kPresetDeck, 0, 1, 2})
        if (preset_fits(p)) return p;
    return kPresetCustom;
}
static int shown_preset() {   // ... as the player sees it: this PC's own one only with what Auto gives (4x picked by hand where Auto gives 3x is a choice of his own)
    const int p = current_preset();
    return p == pc_preset() && scale_index() != auto_scale() ? kPresetCustom : p;
}
static void take_preset(int p) {   // all of it but the resolution
    const Preset &k = kPresets[p];
    g_set.aa = k.aa, g_set.look = k.look, g_set.text = k.text, g_set.distant = k.distant, g_set.detail = true;
    g_set.hd = k.hd, g_set.hd_auto = k.hd == hd_by_card();
    g_set.world_hd = k.world && !on_deck() && !no_world(), g_set.film_hd = k.film && !on_deck();
    g_set.deck = p == kPresetDeck;
    if (g_set.deck && g_set.vsync == 2) g_set.vsync = 0;
    if (g_set.deck && on_deck()) g_set.shape = 2;   // (its screen's)
    g_set.fps60 = k.fps60 && !no_60();
    if (g_set.fps60 || g_set.deck) g_set.hz60 = false;   // (one or the other)
}
static void try_60_again();
static void apply_preset(int p) {
    if (p < 0 || p >= kPresetCustom) return;
    try_60_again();   // (chosen by hand)
    take_preset(p);
    g_set.res = p == pc_preset() ? 0 : kPresets[p].scale + 1;   // (this PC's own: Auto, which steps down by itself when the card does not keep up)
}
static int g_preset_shown = kPresetCustom;   // what the Preset row shows (all_rows)
static bool g_mods_read = false, g_mods_heavy = false;   // the mods were looked for (mods.inc); there are thousands of files, read again less often
static std::string mods_off_line();
static bool letters_by_hd() { return g_set.hd || g_set.world_hd || g_set.film_hd || !g_textures.empty(); }   // HD letters on "auto" (the game does the same, gpu.cpp load_letters)
// The defaults: the preset of this PC, with the resolution on Auto
static Settings default_settings() {
    Settings d;
    const Preset &k = kPresets[pc_preset()];
    d.aa = k.aa, d.look = k.look, d.text = k.text, d.distant = k.distant;
    d.hd = k.hd, d.hd_auto = k.hd == hd_by_card();
    d.world_hd = k.world && !no_world(), d.film_hd = k.film;
    d.fps60 = k.fps60 && !no_60(), d.rate = d.fps60 ? 1 : 0;
    d.deck = on_deck(), d.shape = own_shape();
    d.letters = letters_by_hd();   // (they go with the HD options as they are now)
    return d;
}

static std::string read_text(const std::wstring &p) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    std::string s;
    char buf[8192];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof buf, &got, nullptr) && got) s.append(buf, got);
    CloseHandle(f);
    return s;
}
static void write_text(const std::wstring &p, const std::string &s) {
    ++g_files;
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD put = 0;
    WriteFile(f, s.data(), static_cast<DWORD>(s.size()), &put, nullptr);
    CloseHandle(f);
}
static std::string squash(std::string s) {
    std::string o;
    for (char c : s) if (isalnum(static_cast<unsigned char>(c))) o += static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return o;
}
// the value of `name` in an ini text (the last line wins, as in the game's reader)
static bool ini_get(const std::string &text, const std::string &name, std::string &value) {
    bool found = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (squash(line.substr(0, eq)) == squash(name)) { value = squash(line.substr(eq + 1)); found = true; }
    }
    return found;
}
// the value of `name` as written (trimmed), for a path
static bool ini_get_raw(const std::string &text, const std::string &name, std::string &value) {
    bool found = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (squash(line.substr(0, eq)) != squash(name)) continue;
        std::string v = line.substr(eq + 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' ' || v.back() == '\t')) v.pop_back();
        size_t start = 0;
        while (start < v.size() && (v[start] == ' ' || v[start] == '\t')) ++start;
        value = v.substr(start);
        found = true;
    }
    return found;
}
static std::string to_utf8(const std::wstring &w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}
static std::wstring from_utf8(const std::string &u) {
    if (u.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, u.c_str(), static_cast<int>(u.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u.c_str(), static_cast<int>(u.size()), out.data(), n);
    return out;
}

// the text with `name`'s line set to `line` (the last such line replaced, or added at the end)
static std::string ini_set(const std::string &text, const std::string &name, const std::string &line) {
    std::vector<std::string> rows;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        rows.push_back(text.substr(pos, end - pos));
        pos = end + 1;
    }
    // (the name is compared squashed, as ini_get does: "cheat_ap2" and "albhed_subtitles" were never found before 19/12, so each save
    // added another line and the launcher read them back as off; the copies of such a line are removed, the first one is replaced)
    int found = -1;
    std::vector<std::string> kept;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const size_t eq = rows[i].find('=');
        const bool same = eq != std::string::npos && !rows[i].empty() && rows[i][0] != '#' && rows[i][0] != ';' && squash(rows[i].substr(0, eq)) == squash(name);
        if (same && found >= 0) continue;
        if (same) found = static_cast<int>(kept.size());
        kept.push_back(rows[i]);
    }
    rows.swap(kept);
    const bool cr = found >= 0 && !rows[found].empty() && rows[found].back() == '\r';
    if (found >= 0) rows[found] = line + (cr ? "\r" : "");
    else rows.push_back(line);
    std::string out;
    for (const std::string &r : rows) out += r + "\n";
    return out;
}
#include "build_game.inc"

#ifdef FFX_PAL
// ---- the discs this PC has (the Discs tab, 2026-12-27): the language of the texts is a disc, and the voices can be those of another one, the first Japanese disc (engine voices.cpp). The images are
// found by themselves, in games\ffx and beside the ones in use: at the start, and again every few seconds while the tab is open (WM_TIMER). Only an image with the size of one of these discs, or
// with the game's name, is opened: a folder can have hundreds of games.
constexpr int kInternational = 5, kFirstJapanese = 6;   // (the numbers of kDiscs, and after them the first Japanese disc: only its voices are used)
static const wchar_t *const kDiscNames[] = {L"Final Fantasy X (Europe, SCES-50490)", L"Final Fantasy X (France, SCES-50491)", L"Final Fantasy X (Germany, SCES-50492)", L"Final Fantasy X (Italy, SCES-50493)",
                                            L"Final Fantasy X (Spain, SCES-50494)", L"Final Fantasy X International (Japan, SLPS-25088)", L"Final Fantasy X (Japan, 2001, SLPS-25050)"};
static const wchar_t *const kSerials[] = {L"SCES-50490", L"SCES-50491", L"SCES-50492", L"SCES-50493", L"SCES-50494", L"SLPS-25088", L"SLPS-25050"};
static std::wstring g_voices_iso;   // the image of the first Japanese disc, when it was chosen by hand (launcher.ini "voices_iso")
static bool g_voices_new = false;   // Recomp Launcher gives it for the first time (--voices=, an add-on of its setup): the voices go to Japanese, which is what it was given for (load_settings)
static int kind_of(const std::wstring &path) {
    const std::string boot = boot_line(path);
    for (int i = 0; i < static_cast<int>(sizeof kDiscs / sizeof *kDiscs); ++i)
        if (boot.find(kDiscs[i].program) != std::string::npos) return i;
    return boot.find("SLPS_250.50") != std::string::npos ? kFirstJapanese : -1;
}
struct HaveDisc { std::wstring path; int kind; };
static std::wstring folder_of(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}
static const std::vector<HaveDisc> &have_discs(bool again = false) {
    static std::vector<HaveDisc> found;
    static std::map<std::wstring, std::pair<ULONGLONG, int>> known;   // of each image: its size and time in one number, and which disc it is
    static const ULONGLONG sizes[] = {4598169600ull, 4598792192ull, 4600725504ull, 4598693888ull, 4600692736ull, 4527521792ull, 4584144896ull};
    static bool looked = false;
    if (looked && !again) return found;
    looked = true;
    std::vector<std::wstring> folders = {g_dir + L"\\games\\ffx\\"};
    for (const std::wstring &p : {folder_of(g_iso), folder_of(g_voices_iso)})
        if (!p.empty() && std::find(folders.begin(), folders.end(), p) == folders.end()) folders.push_back(p);
    found.clear();
    for (const std::wstring &folder : folders) {
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW((folder + L"*.iso").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            const ULONGLONG bytes = (static_cast<ULONGLONG>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            const std::wstring path = folder + fd.cFileName;
            std::wstring low = fd.cFileName;
            for (wchar_t &c : low) c = static_cast<wchar_t>(std::towlower(c));
            const bool named = low.find(L"final fantasy") != std::wstring::npos || low.find(L"ffx") != std::wstring::npos || low.find(L"final_fantasy") != std::wstring::npos || path == g_iso || path == g_voices_iso;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (!named && std::find(std::begin(sizes), std::end(sizes), bytes) == std::end(sizes))) continue;
            const ULONGLONG mark = bytes ^ (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) ^ fd.ftLastWriteTime.dwLowDateTime;
            auto &k = known[path];
            if (k.first != mark) k = {mark, kind_of(path)};
            if (k.second >= 0) found.push_back({path, k.second});
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return found;
}
static const HaveDisc *have_kind(int kind) {
    for (const HaveDisc &d : have_discs())
        if (d.kind == kind) return &d;
    return nullptr;
}
static int disc_now() { const Disc *d = the_disc(); return d ? static_cast<int>(d - kDiscs) : -1; }
// ---- the Japanese voices: read from their disc, or from a copy of only them in cache\voices
static std::wstring voices_copy() { return g_data + L"\\cache\\voices\\japanese.bin"; }
static bool voices_copied() { return exists(voices_copy()); }
// A copy made before 1.0.16 has no films in it: their sound (0x4000 | its group) came then. Looked at again only when the file is another one.
static bool voices_whole() {
    static std::wstring path;
    static unsigned long long stamp = 0;
    static bool whole = false;
    WIN32_FILE_ATTRIBUTE_DATA a{};
    const std::wstring copy = voices_copy();
    if (!GetFileAttributesExW(copy.c_str(), GetFileExInfoStandard, &a)) return false;
    const unsigned long long now = (static_cast<unsigned long long>(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime) ^ (static_cast<unsigned long long>(a.nFileSizeLow) << 20);
    if (path == copy && stamp == now) return whole;
    path = copy, stamp = now, whole = false;
    const HANDLE f = CreateFileW(copy.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    unsigned char head[12], entry[16];
    if (read_at(f, 0, head, sizeof head) && std::memcmp(head, "PS2VOICE", 8) == 0)
        for (unsigned i = 0; !whole && i < le32(head + 8) && i < 500 && read_at(f, 12 + i * 16ull, entry, sizeof entry); ++i) whole = (le32(entry) & 0xC000u) == 0x4000u;
    CloseHandle(f);
    return whole;
}
static std::wstring voices_disc() {   // the image of their disc
    if (!g_voices_iso.empty() && exists(g_voices_iso)) return g_voices_iso;
    const HaveDisc *d = have_kind(kFirstJapanese);
    return d ? d->path : std::wstring();
}
static std::wstring voices_source() {
    if (voices_whole()) return voices_copy();
    const std::wstring disc = voices_disc();
    return !disc.empty() ? disc : voices_copied() ? voices_copy() : std::wstring();
}
static std::atomic<int> g_copying{-1};       // how much is copied, in thousandths; -1: nothing is being copied
static std::atomic<int> g_copy_failed{0};    // 1 no space, 2 the image could not be read or the copy written
static std::atomic<bool> g_game_on{false};   // the game is running: the copy goes on behind it, with the disk's lowest priority
// The copy (engine voices.cpp reads it): "PS2VOICE", how many files, for each its group, its number, its first sector here and its bytes; then the files, each from the start of a sector. The spoken
// lines are the groups of files 25 (the index of all lines and the scenes) and 27 of the disc's own list; the shouts of a battle one more file; and a bank of effects with voices in it goes as a file
// of its own, 0x8000 | its group and its number (assets\voices\voices.txt says which: "shouts", "banks"). The sound of a film too: 0x4000 | its group and the number of its header (assets\voices\
// films.sums says which films, and with which pictures its blocks are): how many blocks, where in here each one begins and where the last one ends, and the blocks: what they are (0 plain samples, 1
// steps, 2 packed steps) and their bytes, as on the disc, without the second sound that disc has for receivers.
struct FilmSound { unsigned group, file, blocks; std::vector<std::pair<unsigned, int>> steps; };
static std::vector<FilmSound> film_sounds() {
    std::vector<FilmSound> v;
    const std::string b = read_text(rules_file(L"voices", L"films.sums"));
    size_t at = 12;
    if (b.size() < at || std::memcmp(b.data(), "PS2FILMS", 8) != 0) return v;
    const auto next = [&] { const unsigned x = at + 4 <= b.size() ? le32(reinterpret_cast<const unsigned char *>(b.data()) + at) : 0; at += 4; return x; };
    for (unsigned n = le32(reinterpret_cast<const unsigned char *>(b.data()) + 8); n && at < b.size() && v.size() < 200; --n) {
        const unsigned id = next();
        next();
        FilmSound f{id >> 16, id & 0xFFFFu, 0, {}};
        for (unsigned k = next(); k && at < b.size(); --k) {
            const unsigned block = next();
            f.steps.emplace_back(block, static_cast<int>(next()));
        }
        v.push_back(std::move(f));
    }
    return v;
}
static int copy_voices(const std::wstring &from, const std::wstring &to) {
    const HANDLE f = CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 2;
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close_f{f};
    unsigned char head[32];
    if (!read_at(f, 279ull * 2048, head, sizeof head) || le32(head + 8) != 279 || le32(head + 12) != 48) return 2;
    const unsigned list_bytes = le32(head + 20), group_bytes = le32(head + 28);
    if (list_bytes < 1024 || list_bytes > (1u << 20) || group_bytes < 64 || group_bytes > 4096) return 2;
    std::vector<unsigned char> list(list_bytes), groups(group_bytes);
    if (!read_at(f, le32(head + 16) * 2048ull, list.data(), list_bytes) || !read_at(f, le32(head + 24) * 2048ull, groups.data(), group_bytes)) return 2;
    const auto first_of = [&](unsigned g) { return static_cast<int>(static_cast<short>(groups[g * 2] | groups[g * 2 + 1] << 8)); };
    struct Part { unsigned group, file, sector, bytes; };
    std::vector<Part> parts;
    unsigned long long total = 0;
    for (const unsigned g : {25u, 27u}) {
        const int start = first_of(g);
        int end = static_cast<int>(list_bytes / 4) - 1;
        for (unsigned k = 0; k < group_bytes / 2; ++k)
            if (first_of(k) > start) end = std::min(end, first_of(k));
        for (int k = start; start >= 0 && k < end; ++k) {
            const unsigned e = le32(&list[static_cast<size_t>(k) * 4]), n = le32(&list[static_cast<size_t>(k) * 4 + 4]);
            if ((e & 0x800000u) || (n & 0x3FFFFFu) <= (e & 0x3FFFFFu)) continue;
            const unsigned bytes = ((n & 0x3FFFFFu) - (e & 0x3FFFFFu)) * 2048 - (e >> 24) * 8;
            parts.push_back({g, static_cast<unsigned>(k - start), e & 0x3FFFFFu, bytes}), total += (bytes + 2047) / 2048 * 2048ull;
        }
    }
    const auto place = [&](unsigned g, unsigned file, unsigned &sector, unsigned &bytes) {   // a file of a group, by its number
        if (g >= group_bytes / 2 || first_of(g) < 0) return false;
        const size_t k = static_cast<size_t>(first_of(g)) + file;
        if (k + 1 >= list_bytes / 4 || (le32(&list[k * 4]) & 0x800000u)) return false;
        sector = le32(&list[k * 4]) & 0x3FFFFFu;
        const unsigned next = le32(&list[k * 4 + 4]) & 0x3FFFFFu;
        if (next <= sector) return false;
        bytes = (next - sector) * 2048 - (le32(&list[k * 4]) >> 24) * 8;
        return true;
    };
    const auto add_part = [&](const Part &p) { parts.push_back(p), total += (p.bytes + 2047) / 2048 * 2048ull; };
    const std::string rules = read_text(rules_file(L"voices", L"voices.txt"));
    for (size_t at_line = 0; at_line < rules.size();) {
        size_t end = rules.find('\n', at_line);
        if (end == std::string::npos) end = rules.size();
        const std::string line = rules.substr(at_line, end - at_line);
        at_line = end + 1;
        unsigned g = 0, a = 0, b = 0, sector = 0, bytes = 0;
        int used = 0;
        if (std::sscanf(line.c_str(), "shouts %u %u", &g, &a) == 2) {
            if (std::none_of(parts.begin(), parts.end(), [&](const Part &p) { return p.group == g && p.file == a; }) && place(g, a, sector, bytes)) add_part({g, a, sector, bytes});
        } else if (std::sscanf(line.c_str(), "banks %u %u %u%n", &g, &a, &b, &used) == 3) {
            unsigned where = 0, all = 0;
            if (!place(g, a, sector, bytes) || !place(g, b, where, all) || bytes > (1u << 20)) continue;
            std::vector<unsigned char> index(bytes);
            if (!read_at(f, sector * 2048ull, index.data(), bytes)) return 2;
            for (const char *c = line.c_str() + used; *c;) {
                char *after = nullptr;
                const unsigned long k = std::strtoul(c, &after, 10);
                if (after == c) break;
                c = after;
                if (k * 4 + 4 > bytes || le32(&index[k * 4]) == 0xFFFFFFFFu) continue;
                const unsigned first = le32(&index[k * 4]);
                unsigned next = all / 2048;
                for (size_t i = 0; i + 4 <= bytes; i += 4)
                    if (const unsigned v = le32(&index[i]); v != 0xFFFFFFFFu && v > first) next = std::min(next, v);
                if (next > first && next - first <= 4096) add_part({0x8000u | g, static_cast<unsigned>(k), where + first, (next - first) * 2048});
            }
        }
    }
    if (parts.size() < 20 || parts.size() > 300) return 2;
    // the films: each picture's bytes are 16 of its own, the picture, and with every fourth one or so a block of sound
    struct FilmPart { unsigned group, file, at = 0, bytes = 0; std::vector<unsigned long long> places, sizes; };
    std::vector<FilmPart> reels;
    unsigned long long pictures = 0;   // the bytes of the pictures the blocks are with: what is read
    for (const FilmSound &m : film_sounds()) {
        FilmPart p{m.group, m.file, 0, 0, {}, {}};
        unsigned sector = 0, bytes = 0, data = 0, all = 0;
        if (!place(m.group, m.file, sector, bytes) || !place(m.group, m.file + 1, data, all) || bytes < 132 || bytes > (1u << 20)) return 2;
        std::vector<unsigned char> h(bytes);
        if (!read_at(f, sector * 2048ull, h.data(), bytes)) return 2;
        std::vector<unsigned> sizes;
        for (size_t i = 128; i + 4 <= bytes && le32(&h[i]); i += 4) sizes.push_back(le32(&h[i]));
        std::vector<unsigned long long> from{data * 2048ull};
        for (const unsigned n : sizes) from.push_back(from.back() + n);
        if (sizes.empty() || from.back() > data * 2048ull + all) return 2;
        for (long long b = 0;; ++b) {
            int more = 0;
            for (const auto &[at_block, k] : m.steps)
                if (b >= at_block) more = k;
            const long long k = b * 4 + more;
            if (k < 0 || k >= static_cast<long long>(sizes.size())) break;
            p.places.push_back(from[static_cast<size_t>(k)]), p.sizes.push_back(sizes[static_cast<size_t>(k)]), pictures += sizes[static_cast<size_t>(k)];
        }
        reels.push_back(std::move(p));
    }
    const unsigned long long films_room = pictures / 2;   // (about a third of it is sound)
    make_dirs(folder_of(to).substr(0, folder_of(to).size() - 1));
    ULARGE_INTEGER room{};
    if (GetDiskFreeSpaceExW(folder_of(to).c_str(), &room, nullptr, nullptr) && room.QuadPart < total + films_room + (64ull << 20)) return 1;
    const std::wstring part_name = to + L".part";
    HANDLE o = CreateFileW(part_name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (o == INVALID_HANDLE_VALUE) return 2;
    std::vector<unsigned char> top((12 + (parts.size() + reels.size()) * 16 + 2047) / 2048 * 2048);
    const auto put = [&](size_t at, unsigned v) { for (int i = 0; i < 4; ++i) top[at + static_cast<size_t>(i)] = static_cast<unsigned char>(v >> (8 * i)); };
    std::memcpy(top.data(), "PS2VOICE", 8), put(8, static_cast<unsigned>(parts.size() + reels.size()));
    unsigned at = static_cast<unsigned>(top.size() / 2048);
    for (size_t i = 0; i < parts.size(); ++i) put(12 + i * 16, parts[i].group), put(16 + i * 16, parts[i].file), put(20 + i * 16, at), put(24 + i * 16, parts[i].bytes), at += (parts[i].bytes + 2047) / 2048;
    DWORD got = 0;
    bool ok = WriteFile(o, top.data(), static_cast<DWORD>(top.size()), &got, nullptr) && got == top.size();
    std::vector<unsigned char> buffer(4u << 20);
    unsigned long long done = 0;
    bool behind = false;
    for (const Part &p : parts)
        for (unsigned long long k = 0, n = (p.bytes + 2047) / 2048 * 2048ull; ok && k < n; k += buffer.size()) {
            if (g_game_on && !behind) behind = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != 0;
            const DWORD now = static_cast<DWORD>(std::min<unsigned long long>(buffer.size(), n - k));
            ok = read_at(f, p.sector * 2048ull + k, buffer.data(), now) && WriteFile(o, buffer.data(), now, &got, nullptr) && got == now;
            done += now, g_copying = static_cast<int>(done * 1000 / (total + pictures));
        }
    const auto seek = [&](unsigned long long to) { LARGE_INTEGER p; p.QuadPart = static_cast<long long>(to); return SetFilePointerEx(o, p, nullptr, FILE_BEGIN) != 0; };
    const auto write = [&](const void *what, size_t n) { return !n || (WriteFile(o, what, static_cast<DWORD>(n), &got, nullptr) && got == n); };
    for (FilmPart &p : reels) {
        p.at = at;
        const size_t blocks = p.places.size();
        std::vector<unsigned char> table((blocks + 2) * 4), out(table);
        const auto put_table = [&](size_t where, unsigned v) { for (int i = 0; i < 4; ++i) table[where + static_cast<size_t>(i)] = static_cast<unsigned char>(v >> (8 * i)); };
        size_t n = 0;
        unsigned long long size = table.size();
        for (size_t b = 0; ok && b < blocks; ++b) {
            if (g_game_on && !behind) behind = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != 0;
            std::vector<unsigned char> c(static_cast<size_t>(p.sizes[b]));
            ok = c.size() >= 64 && read_at(f, p.places[b], c.data(), static_cast<DWORD>(c.size()));
            done += c.size(), g_copying = static_cast<int>(done * 1000 / (total + pictures));
            if (!ok) break;
            const size_t sound = static_cast<size_t>(le32(c.data())) + 16;
            const unsigned kind = sound + 16 < c.size() ? le32(&c[sound]) : 0;
            if (!kind) {   // (the pictures after the last block have none)
                if (b + 3 < blocks) ok = false;
                break;
            }
            const size_t rest = c.size() - sound - 16;
            const size_t bytes = kind > 0xFFu ? 25600u : le32(&c[sound + 8]) - le32(&c[sound + 12]);
            if (bytes < 5 || bytes > rest) { ok = false; break; }
            put_table(4 + b * 4, static_cast<unsigned>(size)), n = b + 1;
            const unsigned char what[4] = {static_cast<unsigned char>(kind > 0xFFu ? 0 : kind & 0x11u ? 2 : 1), 0, 0, 0};
            out.insert(out.end(), what, what + 4), out.insert(out.end(), &c[sound + 16], &c[sound + 16] + bytes), size += 4 + bytes;
            if (out.size() > (4u << 20)) ok = write(out.data(), out.size()), out.clear();
        }
        for (size_t b = n; b <= blocks; ++b) put_table(4 + b * 4, static_cast<unsigned>(size));
        put_table(0, static_cast<unsigned>(n));
        out.resize(out.size() + static_cast<size_t>((2048 - size % 2048) % 2048));
        ok = ok && n && write(out.data(), out.size());
        p.bytes = static_cast<unsigned>(size), at += static_cast<unsigned>((size + 2047) / 2048);
        ok = ok && seek(p.at * 2048ull) && write(table.data(), table.size()) && seek(at * 2048ull);
        if (!ok) break;
    }
    for (size_t i = 0; i < reels.size(); ++i) {
        const size_t k = (parts.size() + i) * 16;
        put(12 + k, 0x4000u | reels[i].group), put(16 + k, reels[i].file), put(20 + k, reels[i].at), put(24 + k, reels[i].bytes);
    }
    ok = ok && seek(0) && write(top.data(), top.size());
    ok = FlushFileBuffers(o) && ok;
    CloseHandle(o);
    if (ok) ok = MoveFileExW(part_name.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(part_name.c_str());
    return ok ? 0 : 2;
}
static void start_copying() {
    const std::wstring from = voices_disc();
    if (g_copying >= 0 || voices_whole() || from.empty()) return;
    g_copying = 0;
    std::thread([from, to = voices_copy()] { const int r = copy_voices(from, to); g_copy_failed = r, g_copying = -1; }).detach();
}
#else
static void start_copying() {}
static bool voices_copied() { return false; }
static bool voices_whole() { return false; }
#endif

// The disc Recomp Launcher gives (--game=...), unless another one was chosen in this window since it last gave the same (launcher.ini "given"): the player's last choice counts
static void load_iso();
static void save_iso();
static std::wstring launcher_ini();
static void take_game(const std::wstring &given) {
    std::string raw;
    const std::string ini = read_text(launcher_ini());
    const bool same = ini_get_raw(ini, "given", raw) && from_utf8(raw) == given;
    g_iso.clear(), load_iso();
    if (same && (!g_iso.empty() || (!g_disc.empty() && ini_get_raw(ini, "iso", raw) && raw == "folder"))) return;
    g_iso = given, save_iso();
    if (!same) write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "given", "given = " + to_utf8(given)));
}

// The game keeps keys.ini, its save states and its logs next to the memory card: all of the player's files are in recompdata\savefiles
// (framework.md 3.4; Recomp Launcher backs that folder up).
static std::wstring keys_path() { return saves_dir() + L"\\keys.ini"; }
// Once: what an earlier version kept elsewhere moves into recompdata: savefiles (and before that games\ffx: the card, its backups, keys.ini,
// the save states, the logs), games\ffx\launcher.ini, and the effects already compiled (games\ffx\ee-live, into the cache).
static void move_to_savefiles() {
    make_dirs(saves_dir());
    // only into this folder's own recompdata (the player's data, and Recomp Launcher's {data}); a --data elsewhere (a test) takes nothing
    if (_wcsicmp(g_data.c_str(), (g_dir + L"\\recompdata").c_str()) != 0) return;
    const std::wstring saves = saves_dir(), older = g_dir + L"\\savefiles\\", oldest = g_dir + L"\\games\\ffx\\";
    for (const wchar_t *name : {L"ffx.ps2", L"ffx.backups", L"keys.ini", L"states", L"logs"}) {
        if (!exists(saves + L"\\" + name) && exists(older + name)) MoveFileW((older + name).c_str(), (saves + L"\\" + name).c_str());
        if (!exists(saves + L"\\" + name) && exists(oldest + name)) MoveFileW((oldest + name).c_str(), (saves + L"\\" + name).c_str());
    }
    RemoveDirectoryW((g_dir + L"\\savefiles").c_str());  // only when empty
    if (!exists(g_data + L"\\launcher.ini") && exists(oldest + L"launcher.ini")) MoveFileW((oldest + L"launcher.ini").c_str(), (g_data + L"\\launcher.ini").c_str());
    if (!exists(cache_dir() + L"\\ee-live") && exists(oldest + L"ee-live")) {
        make_dirs(cache_dir());
        MoveFileW((oldest + L"ee-live").c_str(), (cache_dir() + L"\\ee-live").c_str());
    }
}
static std::wstring launcher_ini() { return g_data + L"\\launcher.ini"; }
// The program in the disc in use, as a build's stamp names it (build_game.inc build_stamp): the game is translated from it, and another language's disc has another one (read once for each path)
static const std::string &disc_stamp() {
    static std::wstring of;
    static std::string stamp;
    const std::wstring now = g_iso.empty() && g_disc.empty() ? std::wstring() : disc_arg();
    if (now == of) return stamp;
    of = now, stamp.clear();
    std::vector<unsigned char> elf;
    const Disc *disc = now.empty() ? nullptr : disc_of(now);
    if (disc && read_disc_file(now, disc->program, elf)) {
        char text[24];
        std::snprintf(text, sizeof text, " elf:%08X", crc32_of(elf.data(), elf.size()));
        stamp = text;
    }
    return stamp;
}
// the game's program is built for this release and this disc (recompdata\build\program.ok), and with the disc's effects compiled too (ok)
static bool built_for_release(const std::wstring &marker) {
    std::string id = read_text(g_dir + L"\\sdk\\build_id");
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r' || id.back() == ' ')) id.pop_back();
    const std::string s = read_text(marker);
    return !id.empty() && s.compare(0, id.size(), id) == 0 && s.find(disc_stamp()) != std::string::npos && exists(game_program());   // (a disc that cannot be read has no stamp: any will do)
}
static bool program_built() { return built_for_release(build_dir() + L"\\program.ok"); }
static bool fully_built() { return built_for_release(build_dir() + L"\\ok") && effects_compiled(cache_dir()); }   // and the effects really there (build_game.inc)
static bool g_skip_compile = false;  // the user skipped compiling the game's files beforehand
static bool g_skip_now = false;      // "Skip and play" was clicked while compiling

// The graphics cards of this PC (DXGI, without the software one): name and memory in MB (a card inside the processor counts the
// memory it shares too). Read once, with dxgi.dll loaded only here. The Graphics card row (Advanced) lists them, and the game picks the
// one keys.ini 'gpu' names among its own (Vulkan and Direct3D 12 call a card the same way). (21/12: a GTX 1050 laptop, issue #3.)
struct Card {
    std::wstring name;
    long long mb;
    long long own_mb;  // its own video memory (DXGI's dedicated)
    bool inside;       // inside the processor: integrated graphics
    bool deck = false; // a Steam Deck's
};
// What Vulkan says of a card, found by its PCI numbers or its name: 1 inside the processor, 0 a card of its own, -1 it does not say. The memory of its own that DXGI reports does not tell: under Linux
// (Proton) a Steam Deck says 5 to 6 GB (its driver counts two thirds of all the chip may use as its own), and Windows handhelds set several GB aside. The game asks Vulkan too (gpu.cpp). Overlays (the
// loader's implicit layers) are left out of it.
static int vulkan_inside(UINT vendor, UINT device, const std::wstring &name) {
    struct Kind { UINT vendor, device; int type; std::wstring name; };
    static std::vector<Kind> kinds;
    static bool asked = false;
    if (!asked) {
        asked = true;
        struct Info { int type; const void *next; unsigned flags; const void *app; unsigned layers; const char *const *layer_names; unsigned extensions; const char *const *extension_names; };
        using Any = void(WINAPI *)();
        using Find = Any(WINAPI *)(void *, const char *);
        using Create = int(WINAPI *)(const Info *, const void *, void **);
        using List = int(WINAPI *)(void *, unsigned *, void **);
        using About = void(WINAPI *)(void *, void *);
        using Destroy = void(WINAPI *)(void *, const void *);
        wchar_t had[4];
        const bool ours = !GetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", had, 4) && GetLastError() == ERROR_ENVVAR_NOT_FOUND;
        if (ours) SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", L"~implicit~");
        if (HMODULE vk = LoadLibraryW(L"vulkan-1.dll")) {   // (not let go of: some drivers do not like it)
            const auto find = reinterpret_cast<Find>(reinterpret_cast<void *>(GetProcAddress(vk, "vkGetInstanceProcAddr")));
            const auto create = find ? reinterpret_cast<Create>(reinterpret_cast<void *>(find(nullptr, "vkCreateInstance"))) : nullptr;
            const Info info{1, nullptr, 0, nullptr, 0, nullptr, 0, nullptr};
            void *vulkan = nullptr;
            if (create && create(&info, nullptr, &vulkan) == 0 && vulkan) {
                const auto list = reinterpret_cast<List>(reinterpret_cast<void *>(find(vulkan, "vkEnumeratePhysicalDevices")));
                const auto about = reinterpret_cast<About>(reinterpret_cast<void *>(find(vulkan, "vkGetPhysicalDeviceProperties")));
                const auto destroy = reinterpret_cast<Destroy>(reinterpret_cast<void *>(find(vulkan, "vkDestroyInstance")));
                void *found[16] = {};
                unsigned count = 16;
                if (list && about && list(vulkan, &count, found) >= 0)
                    for (unsigned i = 0; i < std::min(count, 16u); ++i) {
                        alignas(8) unsigned char p[4096] = {};   // VkPhysicalDeviceProperties: API and driver version, vendor, device, type (1 integrated, 2 discrete), name[256]
                        about(found[i], p);
                        unsigned head[5];
                        std::memcpy(head, p, sizeof head);
                        p[20 + 255] = 0;
                        kinds.push_back({head[2], head[3], static_cast<int>(head[4]), from_utf8(reinterpret_cast<const char *>(p + 20))});
                    }
                if (destroy) destroy(vulkan, nullptr);
            }
        }
        if (ours) SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", nullptr);
    }
    for (int by = 0; by < 2; ++by)
        for (const Kind &k : kinds)
            if (by ? k.name == name : k.vendor == vendor && k.device == device) return k.type == 1 ? 1 : k.type == 2 ? 0 : -1;
    return -1;
}
// A Steam Deck's chip: by its name under Linux ("AMD Custom GPU 0405 (RADV VANGOGH)", in the OLED one 0932), or by its number (163F, 1435), which a Deck with Windows on it gives too. The game knows it
// the same way (gpu.cpp).
static bool deck_name(const std::wstring &name) { return name.find(L"VANGOGH") != std::wstring::npos || name.find(L"Custom GPU 0405") != std::wstring::npos || name.find(L"Custom GPU 0932") != std::wstring::npos; }
static bool deck_chip(const std::wstring &name, unsigned vendor, unsigned device) { return deck_name(name) || (vendor == 0x1002 && (device == 0x163F || device == 0x1435)); }
static const std::vector<Card> &cards() {
    static std::vector<Card> list;
    static bool done = false;
    if (done) return list;
    done = true;
    wchar_t test[MAX_PATH] = L"";   // FFX_CARDS (tests): "deck", a Steam Deck's only card in place of this PC's; else a file for what every card says of itself
    GetEnvironmentVariableW(L"FFX_CARDS", test, MAX_PATH);
    if (!std::wcscmp(test, L"deck")) return list.push_back({L"AMD Custom GPU 0932 (RADV VANGOGH)", 6101, 6101, true, true}), list;
    for (const auto &[name, card] : {std::pair<const wchar_t *, Card>{L"chip", {L"Intel(R) UHD Graphics 620", 8200, 128, true}}, {L"small", {L"NVIDIA GeForce GTX 1050", 1978, 1978, false}}, {L"four", {L"NVIDIA GeForce GTX 1050", 4007, 4007, false}}, {L"mx", {L"NVIDIA GeForce MX450", 4100, 4100, false}},
                                     {L"four2", {L"NVIDIA GeForce GTX 1650", 3935, 3935, false}}, {L"four3", {L"AMD Radeon RX 5500 XT", 4059, 4059, false}}, {L"four4", {L"Radeon RX 550 / 550 Series", 4068, 4068, false}},
                                     {L"mid", {L"NVIDIA GeForce GTX 1660 SUPER", 5991, 5991, false}}, {L"fast", {L"NVIDIA GeForce GTX 1070", 8082, 8082, false}}, {L"amd8", {L"AMD Radeon RX 6600 XT", 8176, 8176, false}}})   // (and others' only card)
        if (!std::wcscmp(test, name)) return list.push_back(card), list;
    std::string said;
    using Create = HRESULT(WINAPI *)(REFIID, void **);
    if (HMODULE dx = LoadLibraryW(L"dxgi.dll")) {
        static const GUID kFactory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
        if (auto create = reinterpret_cast<Create>(reinterpret_cast<void *>(GetProcAddress(dx, "CreateDXGIFactory1")))) {
            IDXGIFactory1 *f = nullptr;
            if (SUCCEEDED(create(kFactory1, reinterpret_cast<void **>(&f))) && f) {
                IDXGIAdapter1 *a = nullptr;
                for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
                    DXGI_ADAPTER_DESC1 d{};
                    if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                        long long m = static_cast<long long>(d.DedicatedVideoMemory / 1048576);
                        if (m < 1024) m += static_cast<long long>(d.SharedSystemMemory / 1048576);
                        const std::wstring name = d.Description;
                        bool seen = false;
                        for (const Card &c : list) seen = seen || c.name == name;
                        const long long own = static_cast<long long>(d.DedicatedVideoMemory / 1048576);
                        bool inside = own < 1024;   // (hardly any memory of its own)
                        int says = -1;
                        if ((!inside && d.VendorId != 0x10DE) || test[0]) says = vulkan_inside(d.VendorId, d.DeviceId, name);   // (NVIDIA's are cards of their own: no need to ask)
                        if (!inside && says >= 0) inside = says == 1;
                        if (test[0]) said += to_utf8(name) + ": " + std::to_string(own) + " MB of its own, Vulkan says " + std::to_string(says) + ", taken as " + (inside ? "integrated" : "dedicated") + "\n";
                        if (!seen && !name.empty()) list.push_back({name, m, own, inside, deck_chip(name, d.VendorId, d.DeviceId)});
                    }
                    a->Release();
                }
                f->Release();
            }
        }
        FreeLibrary(dx);
    }
    if (test[0]) write_text(test, said);
    return list;
}

// The card the game will use: the one chosen in the Graphics card row, or with Auto the dedicated one with the most memory (the game takes
// it too, gpu.cpp), else the one with the most memory. (Until 1.0.12 Auto counted the memory integrated graphics share, 32 GB on a PC with
// 64, and could name those.) nullptr: no list.
static const Card *used_card() {
    const std::vector<Card> &list = cards();
    if (g_set.gpu > 0 && g_set.gpu <= static_cast<int>(list.size())) return &list[static_cast<size_t>(g_set.gpu - 1)];
    const Card *best = nullptr;
    for (const Card &c : list)
        if (!best || c.inside < best->inside || (c.inside == best->inside && c.mb > best->mb)) best = &c;
    return best;
}
static bool processor_graphics() {
    const Card *c = used_card();
    return c && c->inside;
}
static bool no_60() {
    static Kept<bool> k;
    return k.get([] {
        std::string v;
        return exists(saves_dir() + L"\\auto_60fps.txt") && !(ini_get(read_text(launcher_ini()), "keep_60", v) && v == "on");   // (keep_60: the player wants it even so)
    });
}
static void try_60_again() { DeleteFileW((saves_dir() + L"\\auto_60fps.txt").c_str()), ++g_files; }
static void keep_60(bool on) {   // launcher.ini: the player wants 60 FPS even so (asked when it was turned off)
    std::string v;
    const std::string l = read_text(launcher_ini());
    if (on || ini_get(l, "keep_60", v)) write_text(launcher_ini(), ini_set(l, "keep_60", on ? "keep_60 = on" : "keep_60 = off")), ++g_files;
}
static bool slow_card();   // the game has measured it, and it is not fast enough for the HD 3D world (below)
static bool full_at_4x();   // ... and 4x leaves it no room for the heavy moments (gpu.cpp card_measured)
static bool world_too_slow();   // ... and not even in the middle: such a card cannot make it at all (gpu.cpp world_most). Between the two its textures come in little by little: that is the player's choice
static bool keeps_world();   // launcher.ini "keep_world": he turned it on by hand on a card of the middle, and it stays on
static void keep_world(bool on);
static bool no_world() { return slow_card() && (world_too_slow() || !keeps_world()); }
// Small cards of their own that also come with 4 GB: 3x is too much for them. Measured on a player's GTX 1050 of 4 GB (issue #3): 10.8 ms a picture at 2x and 14.9 in the heavy moments, so about 20 and 28 at 3x, and the game
// gives 20 at 50 Hz. The model has to end where the name does or before a letter ("RX 550" is not an RX 5500).
static bool small_card(const std::wstring &name) {
    for (const wchar_t *const model : {L"GTX 950", L"GTX 960", L"GTX 965", L"GTX 1050", L"GTX 1630", L"GT 730", L"GT 740", L"GT 1010", L"GT 1030", L"RX 460", L"RX 550", L"RX 560", L"RX 640", L"RX 6300", L"WX 3100", L"WX 3200", L"WX 4100",
                                       L"Quadro M1200", L"Quadro M2000", L"Quadro M2200", L"Quadro P520", L"Quadro P600", L"Quadro P620", L"Quadro P1000", L"T400", L"T500", L"T550", L"T600", L"A310"}) {
        const size_t at = name.find(model), end = at + std::wcslen(model);
        if (at != std::wstring::npos && (at == 0 || !std::iswalnum(name[at - 1])) && (end >= name.size() || !std::iswdigit(name[end]))) return true;
    }
    const size_t mx = name.find(L" MX");   // GeForce MX150 to MX570
    return mx != std::wstring::npos && mx + 3 < name.size() && std::iswdigit(name[mx + 3]);
}
// By the card: 2x inside the processor, with less than 4 GB, or with 4 GB and small (above), 4x from 8 GB up, else 3x. The memory says it only about; from the first play
// on, a card that is slow for the HD 3D world and did not keep up with 60 FPS either is not one for 4x, and the resolution the game had to go down to counts too (auto_resolution.txt, window.cpp auto_lower).
static int card_class() {
    const Card *c = used_card();
    return !c ? kScaleCount - 1 : c->inside || c->own_mb < 3700 || (c->own_mb < 4500 && small_card(c->name)) ? 1 : c->own_mb < 7600 || (slow_card() && no_60()) ? 2 : 3;
}
static bool strong_card() { return used_card() && card_class() == 3; }
static int learnt_scale(const char *what) {   // "max 2": the game was too slow above it; "room 3": it was not, but the heavy moments were (27/12, window.cpp room_second)
    const std::string t = read_text(saves_dir() + L"\\auto_resolution.txt");
    const size_t at = t.find(std::string("\n") + what + " ");
    return at == std::string::npos ? kScaleCount - 1 : std::clamp(std::atoi(t.c_str() + at + 2 + std::strlen(what)), 1, kScaleCount) - 1;
}
static int kept_scale() { return std::min(card_class(), learnt_scale("max")); }
// 4x only on a card that the game has measured as fast, or not yet: on the others (RTX 3060 and 4060 and their like) it leaves nothing for a spell or a change of camera, least of all with 60 FPS (a player's log, 27/12)
static int card_scale() { return std::min({kept_scale(), learnt_scale("room"), full_at_4x() ? 2 : kScaleCount - 1}); }
static bool on_deck() {
    const Card *c = used_card();
    return c && c->deck;
}
// What is compiled once (the effects, the graphics card's programs) is compiled before the player plays, not beside the game (the engine's start screen, PS2_PREPARE=0: none). Not where the player
// chose "Skip and play" in this window: there it stays beside the game, as asked
static bool prepares_first() {
    wchar_t asked[8] = L"";
    GetEnvironmentVariableW(L"PS2_PREPARE", asked, 8);
    return wcscmp(asked, L"0") && (!wcscmp(asked, L"1") || on_deck() || !g_skip_compile || effects_compiled(cache_dir()));
}
// ... in the installation Recomp Launcher makes too: on a Steam Deck (PS2_PREPARE=1: as if on one, for the tests)
static bool prepares_here() {
    wchar_t asked[8] = L"";
    GetEnvironmentVariableW(L"PS2_PREPARE", asked, 8);
    return on_deck() || !wcscmp(asked, L"1");
}

// The preset of this PC, when it was never left, goes with the PC: another screen or card, or a resolution the game had to go down from (launcher.ini "preset_auto": which one it was when the settings were
// written). A file from before 1.0.13 has no lines for the HD options: the preset it had is the one of the same name now. What was changed by hand stays.
static const char *const kPresetNames[] = {"light", "balanced", "quality", "deck", "none"};
// ... and the player is told so, and why, when the launcher opens (the user's request, 26/12): 1 the card did not keep up, and the game went down; 2 the game measured it: too slow for the HD 3D world, and
// 60 FPS did not keep up either; 3 another screen; 4 another card; 5 the same preset, without 60 FPS: the PC did not keep up with it; 6 the same one, without the HD 3D world: the game measured the card, and it is not
// fast enough; 0 something else (launcher.ini "preset_auto_on": the screen and the card it was chosen for)
struct Moved { int from = 0, to = 0, why = -1; };
static Moved g_moved;
static bool another_card(const std::string &l) {
    std::string v;
    const Card *c = used_card();
    const size_t gap = ini_get_raw(l, "preset_auto_on", v) ? v.find(' ') : std::string::npos;
    return gap != std::string::npos && c && squash(v.substr(gap + 1)) != squash(to_utf8(c->name));
}
static int why_moved(const std::string &l) {
    std::string v;
    if (another_card(l)) return 4;
    if (ini_get_raw(l, "preset_auto_on", v) && scale_for(std::atoi(v.c_str())) != screen_scale()) return 3;
    return kept_scale() < card_class() ? 1 : slow_card() ? 2 : 0;
}
static void follow_pc(bool older, const std::string &l) {
    if (on_deck()) return;
    std::string v;
    const bool other = another_card(l);
    if (g_set.world_hd && no_world() && !world_too_slow() && !other && ini_get(l, "preset_without", v) && v.find("world") != std::string::npos) keep_world(true);   // (off when it was written here last, and on now: turned on in the quick menu)
    if (const bool without_60 = g_set.fps60 && no_60(), without_world = g_set.world_hd && no_world(); (without_60 || without_world) && !other) {   // what this PC does not keep up with goes, when it came with the preset
        if (const int p = current_preset(); p < kPresetDeck && (g_set.res != 0 || p == pc_preset())) {
            if (without_60) g_set.fps60 = false;
            if (without_world) g_set.world_hd = false;
            g_moved = {p, p, without_60 ? 5 : 6};
            return;
        }
    }
    if (ini_get(l, "preset_without", v)) g_without_60 = v.find("60fps") != std::string::npos, g_without_world = v.find("world") != std::string::npos;   // (it is tried again when what stopped it is gone)
    int is[kPresetDeck];
    for (int p = 0; p < kPresetDeck; ++p) is[p] = preset_edges(p) && (older || preset_rest(p));
    g_without_60 = g_without_world = false;
    if (other) DeleteFileW((saves_dir() + L"\\auto_resolution.txt").c_str()), try_60_again(), keep_60(false), keep_world(false);   // (learnt on the card before)
    for (int p = 0; p < kPresetDeck; ++p) {
        if (!is[p]) continue;
        const int now = older ? g_set.res == 0 ? pc_preset() : g_set.res == kPresets[p].scale + 1 && (p < 2 || card_class() == 3) ? p : -1
                              : g_set.res == 0 && ini_get(l, "preset_auto", v) && v == kPresetNames[p] ? pc_preset() : -1;
        if (now < 0) continue;
        if (!older && now != p) g_moved = {p, now, why_moved(l)};
        const bool smooth = older && g_set.distant, detail = g_set.detail;
        take_preset(now);
        if (smooth) g_set.distant = 1;
        g_set.detail = detail;
        return;
    }
}
static void load_settings() {
    const std::string k = read_text(keys_path());
    std::string v;
    g_set.gpu = 0;   // (the card first: the defaults go by it)
    if (ini_get_raw(k, "gpu", v) && squash(v) != "auto")
        for (size_t i = 0; i < cards().size(); ++i)
            if (squash(to_utf8(cards()[i].name)) == squash(v)) g_set.gpu = static_cast<int>(i) + 1;
    const Settings d = default_settings();   // what has no line in the file: the preset of this PC
    const bool older = ini_get(k, "scale", v) && !ini_get(k, "hd_world", v);   // (a file from before 1.0.13: without the HD options)
    // anti-aliasing from three lines: the look's "_edges" (FXAA), taa and smaa
    bool edges = d.aa == 1, temporal = false, smaa = d.aa >= 4;
    g_set.look = d.look, g_set.text = d.text, g_set.distant = d.distant;
    g_set.world_hd = d.world_hd && !older, g_set.film_hd = d.film_hd && !older, g_set.fps60 = d.fps60 && !older;
    if (ini_get(k, "look", v)) {
        edges = v.size() > 5 && v.compare(v.size() - 5, 5, "edges") == 0;
        const std::string base = edges ? v.substr(0, v.size() - 5) : v;
        g_set.look = base == "crisp" ? 0 : base == "soft" ? 1 : 2;
    }
    if (ini_get(k, "taa", v)) temporal = v == "on" || v == "1";
    if (ini_get(k, "smaa", v)) smaa = v == "on" || v == "1";
    g_set.aa = smaa ? (temporal ? 5 : 4) : (edges ? 1 : 0) | (temporal ? 2 : 0);
    g_set.shape = d.shape;
    if (ini_get(k, "shape", v)) g_set.shape = v == "43" || v == "0" || v == "normal" ? 0 : v == "169" || v == "1" || v == "wide" || v == "widescreen" ? 1 : v == "1610" ? 2 : 3;
    g_set.res = 0;
    if (ini_get(k, "scale", v) && v != "auto") {
        for (int i = 0; i < kScaleCount; ++i) if (v == std::to_string(kScales[i])) g_set.res = i + 1;
        if (v == "6" || v == "8") g_set.res = kScaleCount;  // 4x
    }
    if (ini_get(k, "sharp2d", v)) g_set.text = v == "soft" ? 0 : v == "sharp" ? 1 : 2;
    if (ini_get(k, "fullscreen", v)) g_set.fullscreen = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "fps", v)) g_set.fps = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "vram", v)) g_set.vram = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "vsync", v)) g_set.vsync = v == "off" || v == "0" || v == "no" ? 2 : v == "always" ? 1 : 0;   // ("on" is auto: what 1.0.14 wrote for everybody)
    if (ini_get(k, "detail", v)) g_set.detail = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "distanttextures", v)) g_set.distant = v == "smooth" || v == "on" || v == "1" ? 1 : 0;
    if (ini_get(k, "refreshnote", v)) g_set.refresh_note = !(v == "off" || v == "0" || v == "no");
    if (ini_get(k, "volume", v)) g_set.volume = std::clamp((std::atoi(v.c_str()) + 5) / 10, 0, 10);
    if (ini_get(k, "icons", v)) g_set.icons = v == "playstation" || v == "ps" || v == "ps2" ? 1 : v == "xbox" ? 2 : v == "nintendo" || v == "switch" ? 3 : v == "keyboard" ? 4 : 0;
    if (ini_get(k, "nintendolayout", v)) g_set.nintendo = !(v == "off" || v == "0" || v == "no");
    if (ini_get(k, "film_skip", v)) g_set.film_skip = v == "on" || v == "1" || v == "yes" || v == "true";
    if (ini_get(k, "albhed_subtitles", v)) g_set.albhed_text = v == "on" || v == "1" || v == "yes" || v == "true";
    if (ini_get(k, "no_random_battles", v)) g_set.no_battles = v == "on" || v == "1" || v == "yes" || v == "true";
    if (ini_get(k, "mods", v)) g_set.mods = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "english_bonus", v)) g_set.bonus_en = v == "on" || v == "1" || v == "yes" || v == "true";
    if (ini_get(k, "japanese_voices", v)) g_set.voices = v == "on" || v == "1" || v == "yes" || v == "true";
    if (!ini_get(k, "hdscenery", v)) g_set.hd = d.hd, g_set.hd_auto = d.hd_auto;
    else g_set.hd_auto = v == "auto", g_set.hd = g_set.hd_auto ? hd_by_card() : v == "on" || v == "1" || v == "yes";
    g_set.deck = ini_get(k, "preset", v) ? v == "deck" : on_deck();
    // a Steam Deck from before 1.0.14 (no V-Sync line) had the console's picture stretched over its screen: its own shape fills the same screen with nothing stretched
    if (g_set.deck && on_deck() && g_set.shape == 3 && !ini_get(k, "vsync", v)) g_set.shape = 2;
    g_set.cheats = 0;
    for (int i = 0; i < kCheatCount; ++i)
        if (ini_get(k, std::string("cheat_") + kCheats[i].name, v) && (v == "on" || v == "1" || v == "yes" || v == "true")) g_set.cheats |= 1 << i;
    const std::string l = read_text(launcher_ini());
    if (ini_get(l, "refresh", v)) g_set.hz60 = v != "50";
    if (ini_get(k, "hd_world", v)) g_set.world_hd = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "film_hd", v)) g_set.film_hd = v == "on" || v == "1" || v == "yes";   // (keys.ini: the quick menu changes them too)
    g_set.letters_auto = !ini_get(k, "hd_letters", v) || v == "auto";
    if (!g_set.letters_auto) g_set.letters = v == "slim" ? 2 : v == "on" || v == "1" || v == "yes" ? 1 : 0;
    if (ini_get(k, "fps60", v)) g_set.fps60 = v == "on" || v == "1" || v == "yes";
    if (g_set.fps60) g_set.hz60 = false;   // (one or the other: the pictures in between go by the 50 Hz game)
    if (ini_get(l, "api", v)) g_set.api = v == "dx12" || v == "d3d12" || v == "direct3d12" ? 1 : 0;
    if (ini_get(l, "updatecheck", v)) g_set.update_check = !(v == "off" || v == "0" || v == "no");
    if (ini_get(l, "steamnewest", v)) g_set.steam_newest = v == "on" || v == "1" || v == "yes";
    std::string raw;
    if (ini_get_raw(l, "textures", raw) && raw != "off") g_textures = from_utf8(raw);
#ifdef FFX_PAL
    if (g_voices_iso.empty() && ini_get_raw(l, "voices_iso", raw) && !raw.empty() && raw != "auto") g_voices_iso = from_utf8(raw);
    if (ini_get(l, "text", v)) g_set.ja_text = v == "ja";
    if (g_voices_new) {
        g_voices_new = false, g_set.voices = 1;
        write_text(keys_path(), ini_set(read_text(keys_path()), "japanese_voices", "japanese_voices = on"));
        write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "voices_given", "voices_given = " + to_utf8(g_voices_iso)));
    }
#endif
    follow_pc(older, l);
}
// the disc image chosen elsewhere, if it is still there and the right version
static void load_iso() {
    std::string raw;
    if (ini_get_raw(read_text(launcher_ini()), "iso", raw) && !raw.empty() && raw != "folder") {
        const std::wstring p = from_utf8(raw);
        if (exists(p) && right_disc(p)) g_iso = p;
    }
}
static void save_iso() {
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "iso", "iso = " + (g_iso.empty() ? std::string("folder") : to_utf8(g_iso))));
}
static void load_language() {
    std::string v;
    // keys.ini first: the game's quick menu (F1) changes the language there too (framework.md 4.2)
    if (ini_get(read_text(keys_path()), "language", v) || ini_get(read_text(launcher_ini()), "language", v)) set_lang(std::max(0, lang_of(v)));
    else set_lang(0);   // English by default (framework.md 4); the language list (top right) changes it
    if (ini_get(read_text(launcher_ini()), "compile", v)) g_skip_compile = v == "skip";
}
static void save_language() {
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "language", std::string("language = ") + lang_code(g_lang)));
    if (exists(keys_path())) write_text(keys_path(), ini_set(read_text(keys_path()), "language", std::string("language = ") + lang_code(g_lang)));
}
// "Skip and play": the compiling beforehand is left for later (launcher.ini "compile = skip"); Play then starts the game at once and what it
// needs is compiled while it runs. "Compile now" goes on from where it stopped.
static void save_skip() {
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "compile", std::string("compile = ") + (g_skip_compile ? "skip" : "full")));
}
static void save_settings() {
    static const char *const kLook[] = {"crisp", "soft", "sharp"};
    static const char *const kShape[] = {"4:3", "16:9", "16:10", "stretch"};
    static const char *const kText[] = {"soft", "sharp", "sharpest"};
    std::string k = read_text(keys_path());
    const bool smaa = g_set.aa >= 4, edges = !smaa && (g_set.aa & 1), temporal = g_set.aa == 5 || (!smaa && (g_set.aa & 2));
    k = ini_set(k, "look", std::string("look = ") + kLook[g_set.look] + (edges ? "_edges" : ""));
    k = ini_set(k, "taa", std::string("taa = ") + (temporal ? "on" : "off"));
    k = ini_set(k, "smaa", std::string("smaa = ") + (smaa ? "on" : "off"));
    k = ini_set(k, "shape", std::string("shape = ") + kShape[g_set.shape]);
    k = ini_set(k, "scale", g_set.res == 0 ? std::string("scale = auto") : "scale = " + std::to_string(kScales[g_set.res - 1]));
    k = ini_set(k, "sharp2d", std::string("sharp_2d = ") + kText[g_set.text]);
    k = ini_set(k, "fullscreen", std::string("fullscreen = ") + (g_set.fullscreen ? "on" : "off"));
    k = ini_set(k, "fps", std::string("fps = ") + (g_set.fps ? "on" : "off"));
    k = ini_set(k, "vram", std::string("vram = ") + (g_set.vram ? "on" : "off"));
    k = ini_set(k, "vsync", std::string("vsync = ") + (g_set.vsync == 2 ? "off" : g_set.vsync ? "always" : "on"));
    k = ini_set(k, "hdscenery", std::string("hd_scenery = ") + (g_set.hd_auto ? "auto" : g_set.hd ? "on" : "off"));
    k = ini_set(k, "preset", std::string("preset = ") + (g_set.deck ? "deck" : "none"));   // (only the Steam Deck one has a name of its own; the others are what the lines above say)
    k = ini_set(k, "hd_world", std::string("hd_world = ") + (g_set.world_hd ? "on" : "off"));
    k = ini_set(k, "film_hd", std::string("film_hd = ") + (g_set.film_hd ? "on" : "off"));
    k = ini_set(k, "hd_letters", std::string("hd_letters = ") + (g_set.letters_auto ? "auto" : g_set.letters == 2 ? "slim" : g_set.letters ? "on" : "off"));
#ifdef FFX_PAL
    k = ini_set(k, "fps60", std::string("fps60 = ") + (g_set.fps60 ? "on" : "off"));
#endif
    k = ini_set(k, "mods", std::string("mods = ") + (g_set.mods ? "on" : "off"));
    k = ini_set(k, "detail", std::string("detail = ") + (g_set.detail ? "on" : "off"));
    k = ini_set(k, "distanttextures", std::string("distant_textures = ") + (g_set.distant ? "smooth" : "normal"));
    k = ini_set(k, "refreshnote", std::string("refresh_note = ") + (g_set.refresh_note ? "on" : "off"));
    k = ini_set(k, "volume", "volume = " + std::to_string(g_set.volume * 10));
    static const char *const kIcons[] = {"auto", "playstation", "xbox", "nintendo", "keyboard"};
    k = ini_set(k, "icons", std::string("icons = ") + kIcons[std::clamp(g_set.icons, 0, 4)]);
    k = ini_set(k, "nintendolayout", std::string("nintendo_layout = ") + (g_set.nintendo ? "on" : "off"));
    k = ini_set(k, "film_skip", std::string("film_skip = ") + (g_set.film_skip ? "on" : "off"));
    k = ini_set(k, "albhed_subtitles", std::string("albhed_subtitles = ") + (g_set.albhed_text ? "on" : "off"));
    k = ini_set(k, "no_random_battles", std::string("no_random_battles = ") + (g_set.no_battles ? "on" : "off"));
#ifdef FFX_PAL
    k = ini_set(k, "japanese_voices", std::string("japanese_voices = ") + (g_set.voices ? "on" : "off"));
    k = ini_set(k, "english_bonus", std::string("english_bonus = ") + (g_set.bonus_en ? "on" : "off"));
#endif
    k = ini_set(k, "gpu", "gpu = " + (g_set.gpu > 0 && g_set.gpu <= static_cast<int>(cards().size()) ? to_utf8(cards()[g_set.gpu - 1].name) : std::string("auto")));
    for (int i = 0; i < kCheatCount; ++i) {
        const std::string key = std::string("cheat_") + kCheats[i].name;
        k = ini_set(k, key, key + " = " + ((g_set.cheats >> i) & 1 ? "on" : "off"));
    }
    write_text(keys_path(), k);
    std::string l = read_text(launcher_ini());
#ifdef FFX_PAL
    l = ini_set(l, "refresh", std::string("refresh = ") + (g_set.hz60 ? "60" : "50"));
    l = ini_set(l, "voices_iso", "voices_iso = " + (g_voices_iso.empty() ? std::string("auto") : to_utf8(g_voices_iso)));
    l = ini_set(l, "text", std::string("text = ") + (g_set.ja_text ? "ja" : "en"));
#endif
    l = ini_set(l, "api", std::string("api = ") + (g_set.api ? "dx12" : "vulkan"));
    if (g_mods_read) l = ini_set(l, "mods_off", mods_off_line());
    l = ini_set(l, "textures", "textures = " + (g_textures.empty() ? std::string("off") : to_utf8(g_textures)));
    l = ini_set(l, "updatecheck", std::string("update_check = ") + (g_set.update_check ? "on" : "off"));
    l = ini_set(l, "steamnewest", std::string("steam_newest = ") + (g_set.steam_newest ? "on" : "off"));
    l = ini_set(l, "preset_auto", std::string("preset_auto = ") + kPresetNames[g_set.res == 0 && current_preset() == pc_preset() ? pc_preset() : kPresetCustom]);   // (follow_pc)
    l = ini_set(l, "preset_auto_on", "preset_auto_on = " + std::to_string(screen_lines()) + " " + (used_card() ? to_utf8(used_card()->name) : std::string("?")));
    const Preset &own = kPresets[std::min(pc_preset(), kPresetDeck)];
    const bool is_own = g_set.res == 0 && current_preset() == pc_preset();
    l = ini_set(l, "preset_without", std::string("preset_without = ") + (is_own && own.fps60 && !g_set.fps60 ? is_own && own.world && !g_set.world_hd ? "60fps world" : "60fps" : is_own && own.world && !g_set.world_hd ? "world" : "nothing"));
    l = ini_set(l, "iso", "iso = " + (g_iso.empty() ? std::string("folder") : to_utf8(g_iso)));
    write_text(launcher_ini(), l);
}

// ---- the window
enum Mode { kSettings, kPreparing, kControls };
static Mode g_mode = kSettings;
static HWND g_win = nullptr;
static HANDLE g_child = nullptr;          // this program with --prepare, building the game
static unsigned g_done = 0, g_total = 0;  // its progress, in thousandths (g_total 1000 once it has said something)
static std::wstring g_prog_text;          // what it is doing now
static std::wstring g_prog_error;         // the last "error" line it printed
static bool g_cancelled = false;
static int g_hover = -1, g_focus = 0;
static bool g_confirm_compile = false;    // "Compile again" asks once
static ULONG_PTR g_gdiplus = 0;

struct Row { const wchar_t *label; std::vector<const wchar_t *> values; int *value; bool *toggle; bool folder = false; bool iso = false; bool controls = false; bool cheats = false; int tab = 1; bool preset = false; bool scenery = false; bool films = false; int mod = 0; bool mods_folder = false; int steam = 0; bool button() const { return scenery || films || copy || mods_folder || steam == 1 || steam == 2; } bool rate = false; bool texts = false, voices_iso = false, copy = false; };
// The settings in eight tabs: Game, Discs (the voices and the language of the texts, 27/12), Picture (how the game is drawn), HD (what is made larger, and the packs), Mods (27/12), Display (the window and what is shown on it), Controls, Advanced. Four until
// 25/12; five until 26/12, when the Picture tab had twelve rows, thirteen on a slower card.
static int g_tab = 0;
static const int kTabCount = 8;
static const int kTabOrder[kTabCount] = {0, 6, 1, 5, 7, 2, 3, 4};   // from left to right
static int tab_beside(int tab, int step) {
    int at = 0;
    while (at < kTabCount - 1 && kTabOrder[at] != tab) ++at;
    return kTabOrder[(at + step + kTabCount) % kTabCount];
}
static const wchar_t *tab_name(int t) {
    switch (t) {
    case 0: return T(L"Game", L"Jogo");
    case 1: return T(L"Picture", L"Imagem");
    case 2: return T(L"Display", L"Ecrã");
    case 3: return T(L"Controls", L"Controlos");
    case 5: return L"HD";
    case 6: return T(L"Discs", L"Discos");
    case 7: return T(L"Mods", L"Mods");
    default: return T(L"Advanced", L"Avan\u00e7ado");
    }
}
static std::wstring g_cheats_shown;    // what the Cheats row shows (the ones on, or Off)
static std::wstring g_auto_shown;      // the Resolution row's first choice: "Auto (3x)", the screen's resolution
static std::wstring g_textures_shown;  // what the HD textures row shows (the pack folder's name)
static std::wstring g_iso_shown;       // what the disc image row shows
static std::wstring g_text_shown[7], g_voices_shown, g_copy_shown;   // the Discs tab: the languages of the texts, the disc of the voices, how far their copy is
static int g_text_now = 0;             // the one in use: the five European discs, then International in Japanese and in English
static void keep_text(std::wstring &to, std::wstring now) { if (to != now) to = std::move(now); }   // (rows() made before still point at it)
#include "mods.inc"
#include "steam.inc"
// ---- all the HD scenery at once (gpu.cpp make_all): the paintings are read from the disc, made larger and kept in cache\\hd_scenery; for graphics cards that do not make them as the room appears
static std::wstring g_scenery_shown;   // what its row shows
static std::wstring scenery_dir() { return g_data + L"\\cache\\hd_scenery"; }
static int scenery_kind() { return kScales[scale_index()] >= 3 ? 4 : kScales[scale_index()] == 2 ? 2 : 0; }   // pictures 4x or 2x as large; 0: none at 1x
struct SceneryMade { int kind = -1, count = 0; double mb = 0; };
static const SceneryMade &scenery_made(bool again = false) {
    static SceneryMade m;
    if (!again && m.kind == scenery_kind()) return m;
    m = {scenery_kind(), 0, 0};
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((scenery_dir() + L"\\*-*-r*-" + std::to_wstring(m.kind) + L"x.dds").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do ++m.count, m.mb += (fd.nFileSizeHigh * 4294967296.0 + fd.nFileSizeLow) / 1048576.0;
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return m;
}
static std::string scenery_mark() { const Card *c = used_card(); return c ? to_utf8(c->name) : std::string("?"); }
// What the game measured on a card: ms for a million pixels through the network; 0: not yet
constexpr double kFilmPictures = 65096, kFilmShare = 0.29, kFilmMore = 2.5;   // all the films' pictures; what one takes: this much of a million pixels, and this many ms more
static double card_speed(const std::string &name) {
    double best = 0;
    const std::string all = read_text(scenery_dir() + L"\\card.txt");
    for (size_t at = 0; at < all.size();) {
        size_t nl = all.find('\n', at);
        if (nl == std::string::npos) nl = all.size();
        const std::string line = all.substr(at, nl - at);
        at = nl + 1;
        const size_t eq = line.rfind(" = ");
        if (line.compare(0, name.size(), name) != 0 || eq == std::string::npos) continue;
        if (const double v = std::atof(line.c_str() + eq + 3); v >= 1) best = best > 0 ? std::min(best, v) : v;
    }
    return best;
}
// The card makes the HD scenery as each room appears (gpu.cpp init_chip: a painting in under 45 ms). What the game measured on this card, a line for each card and API in card.txt beside the paintings;
// before the first play, the answer the button got on this card, or else its memory. FFX_FAST_CARD=0 or 1 (tests)
static bool fast_card() {
    wchar_t t[4];
    if (GetEnvironmentVariableW(L"FFX_FAST_CARD", t, 4)) return t[0] == L'1';
    const Card *c = used_card();
    if (!c || processor_graphics()) return false;
    static std::string kept_for;
    static ULONGLONG kept_at = 0;
    static bool kept = false;
    const std::string name = to_utf8(c->name) + ", " + (g_set.api ? "Direct3D 12" : "Vulkan") + ", ";
    if (name == kept_for && GetTickCount64() - kept_at < 1000) return kept;   // (asked for at every drawing of the window)
    const double best = card_speed(name);
    std::string said;
    kept = best > 0 ? best * 0.245 < 45 : (ini_get_raw(read_text(launcher_ini()), "scenery_fast", said) && said == scenery_mark()) || c->own_mb >= 7600;
    kept_for = name, kept_at = GetTickCount64();
    return kept;
}
static bool scenery_not_needed() { return fast_card(); }
static bool slow_card() {   // measured, and not fast
    const Card *c = used_card();
    return c && !c->inside && !fast_card() && card_speed(to_utf8(c->name) + ", " + (g_set.api ? "Direct3D 12" : "Vulkan") + ", ") > 0;
}
static bool full_at_4x() {
    const Card *c = used_card();
    return slow_card() || (c && !c->inside && (c->name.find(L"AMD") != std::wstring::npos || c->name.find(L"Radeon") != std::wstring::npos) && card_speed(to_utf8(c->name) + ", " + (g_set.api ? "Direct3D 12" : "Vulkan") + ", ") >= 80);
}
static const std::string &launcher_lines() { static Kept<std::string> k; return k.get([] { return read_text(launcher_ini()); }); }
static bool world_too_slow() {
    const Card *c = used_card();
    return c && card_speed(to_utf8(c->name) + ", " + (g_set.api ? "Direct3D 12" : "Vulkan") + ", ") > 400;
}
static bool keeps_world() { std::string v; return ini_get(launcher_lines(), "keep_world", v) && v == "on"; }
static void keep_world(bool on) {
    std::string v;
    const std::string l = read_text(launcher_ini());
    if (on || ini_get(l, "keep_world", v)) write_text(launcher_ini(), ini_set(l, "keep_world", on ? "keep_world = on" : "keep_world = off")), ++g_files;
}
static bool scenery_all_made() { std::string v; return ini_get(launcher_lines(), "scenery_all", v) && v.find(std::to_string(scenery_kind()) + "x") != std::string::npos && scenery_made().count > 0; }
// ---- all the HD films at once (film_all.inc): the films are read from the disc, made and kept in cache\\hd_films, 30 seconds a file (an .mp4 and its list): then they play in HD on any card
static std::wstring g_films_shown;   // what its row shows
static std::wstring films_dir() { return g_data + L"\\cache\\hd_films"; }
struct FilmsMade { int count = -1; double mb = 0; };
static const FilmsMade &films_made(bool again = false) {
    static FilmsMade m;
    if (!again && m.count >= 0) return m;
    m = {0, 0};
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((films_dir() + L"\\*-*.mp4").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do ++m.count, m.mb += (fd.nFileSizeHigh * 4294967296.0 + fd.nFileSizeLow) / 1048576.0;
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return m;
}
static bool films_all_made() { std::string v; return ini_get(launcher_lines(), "films_all", v) && v == "done" && films_made().count > 0; }
// Windows writes and reads the files (its Media Foundation: not under Wine), and a dedicated card makes the pictures
static bool films_here() { return !GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"); }
static bool films_can() { return films_here() && !processor_graphics() && !on_deck(); }
static int films_minutes() {   // how long all of them take on this card, about; 0: the game has not measured it yet
    const Card *c = used_card();
    if (!c) return 0;
    double ms = card_speed(to_utf8(c->name) + ", " + (g_set.api ? "Direct3D 12" : "Vulkan") + ", ");
    if (ms <= 0) ms = card_speed(to_utf8(c->name) + ", " + (g_set.api ? "Vulkan" : "Direct3D 12") + ", ");
    return ms > 0 ? std::max(1, static_cast<int>((ms * kFilmShare + kFilmMore) * kFilmPictures / 60000.0 + 0.5)) : 0;
}
static std::wstring films_time() {
    const int m = films_minutes();
    wchar_t t[120];
    if (!m) return T(L"From half an hour on the fastest cards to many hours on others.", L"De meia hora nas placas mais r\u00e1pidas a muitas horas noutras.");
    if (m < 100) std::swprintf(t, 120, T(L"About %d minutes on this card.", L"Cerca de %d minutos nesta placa."), (m + 4) / 5 * 5);
    else std::swprintf(t, 120, T(L"About %d hours on this card.", L"Cerca de %d horas nesta placa."), (m + 30) / 60);
    return t;
}
static std::vector<Row> all_rows() {
    if (g_set.hd_auto) g_set.hd = hd_by_card();   // (another card can have been chosen)
    if (on_deck()) g_set.world_hd = g_set.film_hd = false;   // (not offered on a Deck: below)
    if (g_set.letters_auto) g_set.letters = letters_by_hd();
    g_auto_shown = std::wstring(L"Auto (") + std::to_wstring(kScales[auto_scale()]) + L"x)";
    if (g_iso.empty()) g_iso_shown = T(L"Game folder (games\\ffx)", L"Pasta do jogo (games\\ffx)");
    else {
        const size_t slash = g_iso.find_last_of(L"\\/");
        g_iso_shown = slash == std::wstring::npos ? g_iso : g_iso.substr(slash + 1);
    }
    static const wchar_t *const kVolumes[] = {L"0%", L"10%", L"20%", L"30%", L"40%", L"50%", L"60%", L"70%", L"80%", L"90%", L"100%"};
    g_preset_shown = shown_preset();
    std::vector<Row> r = {
        {T(L"Disc image (.iso)", L"Imagem do disco (.iso)"), {g_iso_shown.c_str()}, nullptr, nullptr, true, true},
        {T(L"Volume", L"Volume"), std::vector<const wchar_t *>(kVolumes, kVolumes + 11), &g_set.volume, nullptr},
        {T(L"Preset", L"Predefini\u00e7\u00e3o"), {preset_text(0), preset_text(1), preset_text(2), L"Steam Deck",
                                                 T(L"Custom", L"Personalizado")}, &g_preset_shown, nullptr},
        {T(L"Picture look", L"Estilo da imagem"), {T(L"Sharp", L"Nítida"), T(L"Crisp", L"Pixel a pixel"), T(L"Soft", L"Suave")}, nullptr, nullptr},
        {T(L"Anti-aliasing", L"Anti-aliasing"), {T(L"Off", L"Desligado"), T(L"Edges (FXAA)", L"Contornos (FXAA)"), T(L"Temporal (TAA)", L"Temporal (TAA)"),
                            T(L"Edges + temporal", L"Contornos + temporal"), L"SMAA", T(L"SMAA + temporal", L"SMAA + temporal")},
         &g_set.aa, nullptr},
        {T(L"Picture shape", L"Formato da imagem"), {L"4:3", L"16:9", L"16:10", T(L"Stretch to window", L"Esticar à janela")}, &g_set.shape, nullptr},
        {T(L"Resolution", L"Resolução"), {g_auto_shown.c_str(), L"1x (416p)", L"2x (832p)", L"3x (1248p)", L"4x (1664p)"}, &g_set.res, nullptr},
        {T(L"Text and menus", L"Texto e menus"), {T(L"Soft", L"Suave"), T(L"Sharp", L"Nítido"), T(L"Sharpest", L"Muito nítido")}, &g_set.text, nullptr},
        {T(L"HD scenery", L"Cenários em HD"), {}, nullptr, &g_set.hd},
        {T(L"HD 3D world", L"Mundo 3D em HD"), {}, nullptr, &g_set.world_hd},
        {T(L"HD films", L"Filmes em HD"), {}, nullptr, &g_set.film_hd},
        {T(L"HD letters", L"Letras em HD"), {L"PS2", L"HD", T(L"HD, slim (1.0.13)", L"HD finas (1.0.13)")}, &g_set.letters, nullptr},
        {T(L"Texture detail", L"Detalhe das texturas"), {}, nullptr, &g_set.detail},
        {T(L"Distant textures", L"Texturas ao longe"), {T(L"Normal", L"Normais"), T(L"Smooth", L"Suaves")}, &g_set.distant, nullptr},
        {T(L"Full screen", L"Ecrã inteiro"), {}, nullptr, &g_set.fullscreen},
        {L"V-Sync", {L"Auto", T(L"On", L"Ligado"), T(L"Off", L"Desligado")}, &g_set.vsync, nullptr},
        {T(L"Show FPS", L"Mostrar FPS"), {}, nullptr, &g_set.fps},
        {T(L"Show VRAM", L"Mostrar VRAM"), {}, nullptr, &g_set.vram},
    };
#ifdef FFX_PAL
    g_set.rate = g_set.fps60 ? 1 : g_set.hz60 && !ntsc_disc() ? 2 : 0;
    if (ntsc_disc()) r.push_back({T(L"Frame rate", L"Imagens por segundo"), {T(L"60 Hz (original)", L"60 Hz (original)"), T(L"60 FPS (smoother motion)", L"60 FPS (movimento mais fluido)")}, &g_set.rate, nullptr});
    else
    r.push_back({T(L"Frame rate", L"Imagens por segundo"), {T(L"50 Hz (original PAL)", L"50 Hz (PAL original)"), T(L"60 FPS (smoother motion)", L"60 FPS (movimento mais fluido)"), T(L"60 Hz (game 20% faster)", L"60 Hz (jogo 20% mais rápido)")},
                 &g_set.rate, nullptr});   // one choice of three (the user's idea, 25/12): with two switches, 60 Hz was taken for 60 FPS
    r.back().rate = true;
#endif
    r.push_back({T(L"Graphics API", L"API gráfica"), {L"Vulkan", L"Direct3D 12"}, &g_set.api, nullptr});
    {   // the graphics card: Auto, then the PC's cards by name
        std::vector<const wchar_t *> choices = {T(L"Auto (the fastest)", L"Automática (a mais rápida)")};
        for (const Card &c : cards()) choices.push_back(c.name.c_str());
        r.push_back({T(L"Graphics card", L"Placa gráfica"), choices, &g_set.gpu, nullptr});
    }
    if (g_textures.empty()) g_textures_shown = T(L"Off  (choose a folder \u203A)", L"Desligadas  (escolher pasta \u203A)");
    else {
        const size_t slash = g_textures.find_last_of(L"\\/");
        g_textures_shown = slash == std::wstring::npos ? g_textures : g_textures.substr(slash + 1);
    }
    r.push_back({T(L"Controls", L"Controlos"), {T(L"Keyboard  (edit \u203A)", L"Teclado  (editar \u203A)")}, nullptr, nullptr, true, false, true});
    r.push_back({T(L"Button icons", L"Ícones dos botões"), {T(L"Auto (what you play with)", L"Auto (o que estiveres a usar)"), L"PlayStation", L"Xbox", L"Nintendo", T(L"Keyboard", L"Teclado")}, &g_set.icons, nullptr});
    if (!ntsc_disc()) r.push_back({T(L"Nintendo layout (A confirms)", L"Disposição Nintendo (A confirma)"), {}, nullptr, &g_set.nintendo});   // (the Japanese disc has it that way by itself)
    r.push_back({T(L"HD textures", L"Texturas HD"), {g_textures_shown.c_str()}, nullptr, nullptr, true});
    if (!scenery_not_needed()) {
        g_scenery_shown = scenery_all_made() ? T(L"All made", L"Todos feitos") : scenery_made().count > 0 ? T(L"Go on\u2026", L"Continuar\u2026") : T(L"Start\u2026", L"Começar\u2026");
        r.push_back({T(L"All the HD backgrounds at once", L"Preparar todos os fundos em HD"), {g_scenery_shown.c_str()}, nullptr, nullptr, true});
        r.back().scenery = true;
    }
    if (films_can()) {
        g_films_shown = films_all_made() ? T(L"All made", L"Todos feitos") : films_made().count > 0 ? T(L"Go on\u2026", L"Continuar\u2026") : T(L"Start\u2026", L"Começar\u2026");
        r.push_back({T(L"All the HD films at once", L"Preparar todos os filmes em HD"), {g_films_shown.c_str()}, nullptr, nullptr, true});
        r.back().films = true;
    }
    if (g_tab == 7 && !g_mods_read) read_mods();
    r.push_back({T(L"Mods", L"Mods"), {}, nullptr, &g_set.mods});
    for (int i = g_mods_from; i < std::min(static_cast<int>(g_mods.size()), g_mods_from + kModRows); ++i) {
        r.push_back({g_mods[static_cast<size_t>(i)].name.c_str(), {}, nullptr, &g_mods[static_cast<size_t>(i)].on});
        r.back().mod = i + 1;
    }
    r.push_back({T(L"Mods folder", L"Pasta dos mods"), {T(L"Open", L"Abrir")}, nullptr, nullptr, true});
    r.back().mods_folder = true;
    r.push_back({T(L"Skip films", L"Saltar filmes"), {}, nullptr, &g_set.film_skip});
    r.push_back({T(L"Al Bhed subtitles translated", L"Legendas Al Bhed traduzidas"), {}, nullptr, &g_set.albhed_text});
    r.push_back({T(L"No random battles", L"Sem lutas aleatórias"), {}, nullptr, &g_set.no_battles});
    if (exists(g_dir + L"\\assets\\saves\\steam.txt")) {   // (the other edition of this launcher has no such list)
        r.push_back({T(L"Saves of the Steam version", L"Saves da versão Steam"), {T(L"Import", L"Importar")}, nullptr, nullptr, true});
        r.back().steam = 1;
        r.push_back({T(L"My saves to the Steam version", L"Os meus saves para a versão Steam"), {T(L"Export", L"Exportar")}, nullptr, nullptr, true});
        r.back().steam = 2;
        g_steam_shown = steam_folder_shown();
        r.push_back({T(L"Folder of the Steam saves", L"Pasta dos saves da Steam"), {g_steam_shown.c_str()}, nullptr, nullptr, true});
        r.back().steam = 3;
        r.push_back({T(L"Played on in both", L"Continuado nos dois"), {T(L"Keep both", L"Ficam os dois"), T(L"Keep the newest", L"Fica o mais recente")}, &g_set.steam_newest, nullptr});
        r.back().steam = 4;
    }
#ifdef FFX_PAL
    {   // the Discs tab: the voices, the language of the texts (each one a disc), and the disc of the Japanese voices
        r.push_back({T(L"Voices", L"Vozes"), {T(L"English", L"Inglês"), T(L"Japanese", L"Japonês")}, &g_set.voices, nullptr});
        r.push_back({T(L"English Audio for Bonus Content", L"Áudio inglês nos conteúdos bónus"), {}, nullptr, &g_set.bonus_en});
        const wchar_t *const names[] = {T(L"English", L"Inglês"), T(L"French", L"Francês"), T(L"German", L"Alemão"), T(L"Italian", L"Italiano"), T(L"Spanish", L"Espanhol"), T(L"Japanese (International)", L"Japonês (International)"), T(L"English (International)", L"Inglês (International)")};
        std::vector<const wchar_t *> shown;
        for (int k = 0; k < 7; ++k) {
            keep_text(g_text_shown[k], names[k]);
            shown.push_back(g_text_shown[k].c_str());
        }
        const int d = disc_now();
        g_text_now = d < 0 ? 0 : d < kInternational ? d : g_set.ja_text ? 5 : 6;
        r.push_back({T(L"Text language", L"Língua dos textos"), shown, &g_text_now, nullptr});
        r.back().texts = true;
        const std::wstring from = voices_source();
        keep_text(g_voices_shown, voices_whole() || (voices_copied() && voices_disc().empty()) ? std::wstring(T(L"On this PC (copied)", L"Neste PC (copiadas)")) : from.empty() ? std::wstring(T(L"None chosen", L"Nenhum escolhido")) : from.substr(folder_of(from).size()));
        r.push_back({T(L"Disc of the Japanese voices", L"Disco das vozes japonesas"), {g_voices_shown.c_str()}, nullptr, nullptr, true});
        r.back().voices_iso = true;
        if (!from.empty()) {
            keep_text(g_copy_shown, voices_whole() ? std::wstring(T(L"Copied", L"Copiadas")) : g_copying >= 0 ? std::to_wstring(g_copying / 10) + L"%" : std::wstring(T(L"Copy", L"Copiar")));
            r.push_back({T(L"Copy the Japanese voices to this PC", L"Copiar as vozes japonesas para este PC"), {g_copy_shown.c_str()}, nullptr, nullptr, true});
            r.back().copy = true;
        }
    }
#endif
    // Cheats: a list of check boxes (any number on); achievements of a run with a cheat on count as casual
    g_cheats_shown.clear();
    for (int i = 0; i < kCheatCount; ++i)
        if ((g_set.cheats >> i) & 1) g_cheats_shown += (g_cheats_shown.empty() ? L"" : L", ") + std::wstring(T(kCheats[i].en, kCheats[i].pt));
    if (g_cheats_shown.empty()) g_cheats_shown = T(L"Off", L"Desligados");
    Row cheats{T(L"Cheats (achievements: casual)", L"Cheats (conquistas: casuais)"), {g_cheats_shown.c_str()}, nullptr, nullptr};   // the warning in the name (the user's request, 19/12)
    cheats.cheats = true;
    r.push_back(cheats);
    for (Row &w : r)
        if (w.value == &g_preset_shown) w.preset = true;
    if (on_deck())   // what a Deck cannot keep up with is not offered there
        r.erase(std::remove_if(r.begin(), r.end(), [](const Row &w) { return w.toggle == &g_set.world_hd || w.toggle == &g_set.film_hd; }), r.end());
    for (Row &w : r) {   // which tab: Game 0, Picture 1 (the rest), Display 2, Controls 3, Advanced 4, HD 5, Discs 6, Mods 7
        if (w.toggle == &g_set.mods || w.mod || w.mods_folder) { w.tab = 7; continue; }
#ifdef FFX_PAL
        if (w.iso || w.texts || w.voices_iso || w.copy || w.value == &g_set.voices || w.toggle == &g_set.bonus_en) { w.tab = 6; continue; }
#endif
        if (w.iso || w.cheats || w.steam || w.value == &g_set.volume || w.toggle == &g_set.albhed_text || w.toggle == &g_set.no_battles || w.toggle == &g_set.film_skip) w.tab = 0;
        else if (w.controls || w.value == &g_set.icons || w.toggle == &g_set.nintendo) w.tab = 3;
        else if (w.value == &g_set.api || w.value == &g_set.gpu) w.tab = 4;
        else if (w.toggle == &g_set.fullscreen || w.value == &g_set.shape || w.value == &g_set.vsync || w.toggle == &g_set.fps || w.toggle == &g_set.vram || w.rate) w.tab = 2;
        else if (w.folder || w.scenery || w.films || w.toggle == &g_set.hd || w.toggle == &g_set.world_hd || w.toggle == &g_set.film_hd || w.value == &g_set.letters) w.tab = 5;
        else w.tab = 1;
    }
    // in the order of what changes the most
    const auto place = [](const Row &w) {
        const void *const order[] = {&g_preset_shown, &g_set.res, &g_set.hd, &g_set.world_hd, &g_set.film_hd, nullptr, &g_set.aa, nullptr, &g_set.text, &g_set.detail, &g_set.distant,   // Picture
                                     &g_set.rate, &g_set.fullscreen, &g_set.shape, &g_set.vsync, &g_set.fps, &g_set.vram};                                                          // Display
        if (w.tab == 6) return w.value == &g_set.voices ? 0 : w.toggle == &g_set.bonus_en ? 1 : w.texts ? 2 : w.iso ? 3 : w.voices_iso ? 4 : 5;
        if (w.scenery) return 2;                                                    // all of it at once, right under HD scenery (the user's request, 25/12)
        if (w.films) return 4;                                                      // ... and the films right under HD films
        if (w.tab == 5 && (w.folder || w.value == &g_set.letters)) return 5;       // the letters and the HD textures, under what is made here
        if (w.tab == 1 && !w.value && !w.toggle) return 6;                          // the picture look
        for (int k = 0; k < static_cast<int>(sizeof order / sizeof *order); ++k)
            if (order[k] && (order[k] == w.value || order[k] == w.toggle)) return k;
        return 99;
    };
    std::stable_sort(r.begin(), r.end(), [&](const Row &a, const Row &b) { return a.tab != b.tab ? a.tab < b.tab : a.tab == 1 || a.tab == 2 || a.tab == 5 || a.tab == 6 ? place(a) < place(b) : false; });
    return r;
}
static std::vector<Row> g_rows;   // while the window is drawn: all of them, made once
static const std::vector<Row> &drawn_rows() { if (g_rows.empty()) g_rows = all_rows(); return g_rows; }
struct Drawing {
    Drawing() { g_rows.clear(), g_drawing = true; }
    ~Drawing() { g_rows.clear(), g_drawing = false; }
};
static std::vector<Row> rows_of(int tab) {
    std::vector<Row> r;
    for (const Row &w : g_drawing ? drawn_rows() : all_rows())
        if (w.tab == tab) r.push_back(w);
    return r;
}
static std::vector<Row> rows() { return rows_of(g_tab); }
// "Show changed" and "Reset section" (VODKA's launcher): a dot beside a setting that is not the default, and a link that puts the tab's back
static bool row_changed(const Row &r) {
    if (r.preset || r.iso || r.controls || r.folder) return false;
    const Settings d = default_settings();
    if (r.cheats) return g_set.cheats != d.cheats;
    const char *base = reinterpret_cast<const char *>(&g_set), *dbase = reinterpret_cast<const char *>(&d);
    if (r.value) {
        const char *at = reinterpret_cast<const char *>(r.value);
        if (at < base || at >= base + sizeof(Settings)) return false;
        return *r.value != *reinterpret_cast<const int *>(dbase + (at - base));
    }
    if (r.toggle) {
        const char *at = reinterpret_cast<const char *>(r.toggle);
        if (at < base || at >= base + sizeof(Settings)) return false;
        return *r.toggle != *reinterpret_cast<const bool *>(dbase + (at - base));
    }
    return g_set.look != d.look;   // the Picture look row
}
static void reset_row(const Row &r) {
    const Settings d = default_settings();
    if (r.toggle == &g_set.hd) g_set.hd_auto = d.hd_auto;
    if (r.value == &g_set.letters) g_set.letters_auto = true;
    if (!row_changed(r)) return;
    if (r.rate) g_set.fps60 = d.fps60, g_set.hz60 = false;
    const char *base = reinterpret_cast<const char *>(&g_set), *dbase = reinterpret_cast<const char *>(&d);
    if (r.cheats) g_set.cheats = d.cheats;
    else if (r.value) *r.value = *reinterpret_cast<const int *>(dbase + (reinterpret_cast<const char *>(r.value) - base));
    else if (r.toggle) *r.toggle = *reinterpret_cast<const bool *>(dbase + (reinterpret_cast<const char *>(r.toggle) - base));
    else g_set.look = d.look;
}
static int changed_in_tab() {
    int n = 0;
    for (const Row &w : rows()) n += row_changed(w) ? 1 : 0;
    return n;
}
static size_t most_rows() {
    size_t n[kTabCount] = {};
    for (const Row &w : g_drawing ? drawn_rows() : all_rows()) ++n[w.tab];
    return *std::max_element(n, n + kTabCount);
}
// look: shown Sharp, Crisp, Soft; stored 2, 0, 1
static int look_index() { return g_set.look == 2 ? 0 : g_set.look == 0 ? 1 : 2; }
static void set_look_index(int i) { g_set.look = i == 0 ? 2 : i == 1 ? 0 : 1; }

// ---- what each picture setting costs, and the resolution that fits this graphics card (2026-12-20, after VODKA's launcher: a player
// with a GTX 1660 SUPER had chosen 4x and never knew what it asked of the card). The game writes gpu_profile.txt beside keys.ini: the
// chip's time a picture by resolution while playing (window.cpp gprof); the advice comes from it, or from the screen before any play.
struct GpuProfile {
    std::wstring card;
    int rate = 50;
    struct Scale { int seconds = 0; double avg = 0, p95 = 0; long long vram = -1; } scale[5];
    long long card_mb = -1;   // the card's video memory, as the game saw it
    bool any = false;
};
static GpuProfile load_profile() {
    GpuProfile p;
    static Kept<std::string> kept;
    const std::string t = kept.get([] { return read_text(saves_dir() + L"\\gpu_profile.txt"); });
    size_t at = 0;
    while (at < t.size()) {
        size_t nl = t.find('\n', at);
        if (nl == std::string::npos) nl = t.size();
        std::string line = t.substr(at, nl - at);
        at = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.compare(0, 5, "card ") == 0) p.card = from_utf8(line.substr(5));
        else if (line.compare(0, 5, "rate ") == 0) p.rate = std::max(1, std::atoi(line.c_str() + 5));
        else if (line.compare(0, 10, "vram_card ") == 0) p.card_mb = std::atoll(line.c_str() + 10);
        else if (line.compare(0, 6, "scale ") == 0) {
            int sc = 0, secs = 0;
            double avg = 0, p95 = 0;
            long long vram = -1;
            if (std::sscanf(line.c_str(), "scale %d seconds %d avg %lf p95 %lf vram %lld", &sc, &secs, &avg, &p95, &vram) >= 4 && sc >= 1 && sc <= 4 && secs >= 10) {
                p.scale[sc] = {secs, avg, p95, vram};
                p.any = true;
            }
        }
    }
    return p;
}
// The profile when it is of the card the game will use; else (the player chose another card since) an empty one: its times and its memory say
// nothing about this card. Only another card of this PC's list counts as another: a driver may spell the name of the same one differently.
static GpuProfile card_profile() {
    GpuProfile p = load_profile();
    const Card *use = used_card();
    if (!use || p.card.empty() || squash(to_utf8(use->name)) == squash(to_utf8(p.card))) return p;
    for (const Card &c : cards())
        if (squash(to_utf8(c.name)) == squash(to_utf8(p.card))) return GpuProfile{};
    return p;
}
// The highest resolution whose heavy moments (p95) stay under 85% of a picture's time, from the one played the longest: the chip's time
// goes with the pixels and a little more (1x to 2x was 4.3 to 5.4 times on a Radeon inside a Ryzen, 20/12: the power 2.2)
static int advised_scale(const GpuProfile &p, int &from, double &from_ms) {
    from = 0;
    for (int s = 1; s <= 4; ++s)
        if (p.scale[s].seconds > (from ? p.scale[from].seconds : 0)) from = s;
    if (!from) return 0;
    from_ms = p.scale[from].p95;
    const double budget = 0.85 * 1000.0 / p.rate;
    int best = 1;
    for (int s = 1; s <= 4; ++s)
        if (from_ms * std::pow(static_cast<double>(s) / from, 2.2) <= budget) best = s;
    return best;
}
// The resolution to recommend: from the time measured on this card, or by the screen before any play (an index in kScales)
static int recommended_scale_index() {
    int from = 0;
    double ms = 0;
    const int best = advised_scale(card_profile(), from, ms);
    return best ? best - 1 : auto_scale();
}
// 60 FPS draws every picture of the game (25 a second) and one more for every refresh: 85 a second, in 85% of the time at most. 0: not even 1x
static double heavy_ms(int scale) {   // (what a heavy picture takes at that resolution on this card; 0: not measured)
    int from = 0;
    double ms = 0;
    advised_scale(card_profile(), from, ms);
    return from ? ms * std::pow(static_cast<double>(scale) / from, 2.2) : 0;
}
static int best_60() {
    if (heavy_ms(1) <= 0) return processor_graphics() ? 1 : 4;   // (never played here: what a card inside the processor may do)
    int best = 0;
    for (int s = 1; s <= 4; ++s) if (heavy_ms(s) * 85 <= 850) best = s;
    return best;
}
// The graphics card the game will use (used_card): its name and memory in MB (integrated graphics count the memory they share too).
static void card_info(std::wstring &name, long long &mb) {
    const Card *c = used_card();
    name = c ? c->name : std::wstring();
    mb = c ? c->mb : -1;
}
// The video memory the game takes, in MB, by resolution and by what is on: measured on an RTX 4090, 25/12 (game + shared; three rooms, a battle and a film in one run per option).
// The box adds up what is on, so it says it before the first play and changes with each option (the user's request, 25/12)
static const long long kVramGame[5] = {0, 410, 700, 680, 1050};      // everything off
static const long long kVramScenery[5] = {0, 0, 270, 800, 1500};   // HD scenery (a card with 8 GB or more keeps a whole room ahead)
static const long long kVramSceneryLess[5] = {0, 0, 270, 430, 1050};   // the same on a smaller card
static const long long kVramSceneryChip[5] = {0, 0, 150, 400, 400};   // and on integrated graphics (the processor makes them)
static const long long kVramWorld[5] = {0, 0, 1050, 1790, 1750};     // HD 3D world, with the scenery it brings along
static const long long kVramFilm[5] = {0, 540, 540, 880, 950};      // HD films alone
static const long long kVramFilmMore[5] = {0, 540, 600, 300, 300};  // with HD scenery on: part of what makes them is there already (with the HD 3D world, all of it)
static const long long kVram60[5] = {0, 250, 50, 270, 650};        // 60 FPS
static const long long kVramPack[5] = {0, 850, 850, 1090, 1100};      // an HD texture pack (at most: it fills up while playing)
// ---- the sidebar (2026-12-20, after VODKA's launcher): the video memory of the choices, and what the setting in focus does and costs
struct SideInfo {
    std::wstring title, text;                                   // the setting in focus, and what it does
    std::vector<std::pair<std::wstring, std::wstring>> facts;   // "Graphics card: A lot", "Video memory: ~0.7 GB at 3x"
    std::wstring advice;                                        // the resolution for this card (the Picture tab)
    long long vram_need = 0, vram_total = -1;                   // the VRAM box: the choices, and the card
    int vram_scale = 1;
};
static SideInfo g_side;
static std::wstring gb(long long mb) {   // "0.7 GB" ("0,7 GB" in Portuguese)
    wchar_t b[32];
    std::swprintf(b, 32, L"%.1f GB", static_cast<double>(mb) / 1024.0);
    std::wstring t = b;
    if (g_lang != 0 && g_lang != 6) std::replace(t.begin(), t.end(), L'.', L',');   // (Japanese writes 0.7 as English does)
    return t;
}
static std::wstring short_card(std::wstring card) {   // the model is enough: "GTX 1660 SUPER"
    if (deck_name(card)) return L"Steam Deck";
    for (const wchar_t *maker : {L"NVIDIA GeForce ", L"NVIDIA ", L"AMD ", L"Intel(R) "})
        if (card.rfind(maker, 0) == 0 && card.size() > std::wcslen(maker) + 2) return card.substr(std::wcslen(maker));
    return card;
}
static const wchar_t *cost_word(int level) {
    switch (level) {
    case 0: return T(L"Nothing", L"Nada");
    case 1: return T(L"Little", L"Pouco");
    case 2: return T(L"Some", L"Algum");
    default: return T(L"A lot", L"Muito");
    }
}
// What each choice asks of the graphics card, in the words above: 0 nothing, 1 little, 2 some, 3 a lot (about twice the work, or more). `choice` is its number in the list; a switch: what it asks
// when it is on. Shown as three small bars beside the option and beside each choice of its list, so the whole page tells what is heavy (the user's request, 25/12)
static int weight_of(const Row &r, int choice) {
    if (r.value == &g_set.res) return choice == 0 ? auto_scale() : choice - 1;   // 1x nothing, 2x little, 3x some, 4x a lot
    if (r.preset) return choice >= 0 && choice < kPresetCustom ? kPresets[choice].scale : scale_index();
    if (r.rate) return choice == 1 ? 3 : choice == 2 ? 1 : 0;   // (60 FPS: 1.6 to 2.5 times the work, measured; 60 Hz: 30 pictures a second and not 25)
    if (r.value == &g_set.aa || r.value == &g_set.distant) return choice > 0 ? 1 : 0;
    if (r.folder) return choice == 1 ? 0 : 1;   // (its list: choose a folder, off)
    if (r.toggle == &g_set.film_hd) return films_all_made() ? 1 : 3;   // (while a film plays; made beforehand they only have to be shown)
    if (r.toggle == &g_set.world_hd) return 2;  // (while a room opens)
    if (r.toggle == &g_set.hd || r.toggle == &g_set.detail) return 1;
    return 0;
}
static bool has_weight(const Row &r) { return r.mod || r.toggle == &g_set.mods ? false : r.toggle ? weight_of(r, 1) > 0 : r.value == &g_set.res || r.preset || r.rate || r.value == &g_set.aa || r.value == &g_set.distant || (r.folder && !r.iso && !r.voices_iso && !r.steam && !r.button()); }
static void info_for(const Row *r) {
    g_side = SideInfo{};
    const GpuProfile p = card_profile();
    const int sc = kScales[scale_index()];
    std::wstring dx_name;
    long long dx_total = -1;
    card_info(dx_name, dx_total);
    g_side.vram_scale = sc;
    const bool chip = processor_graphics();
    g_side.vram_total = p.card_mb > 0 && !(chip && p.card_mb <= 1024 && dx_total > p.card_mb) ? p.card_mb : dx_total;   // (a Steam Deck's own 1 GB is not all it can use)
    const long long vscenery = chip ? kVramSceneryChip[sc] : fast_card() ? kVramScenery[sc] : kVramSceneryLess[sc];
    // (an HD pack's pictures and the ones made here share one space: with a pack, the others add little more than the network that makes them)
    const auto memory = [&](bool hd, bool world, bool film, bool f60) -> long long {
        const bool made = hd || world;
        return kVramGame[sc] + (!g_textures.empty() ? kVramPack[sc] + (made && sc >= 2 && !chip ? 300 : 0) : world ? std::max(vscenery, kVramWorld[sc]) : hd ? vscenery : 0) + (f60 ? kVram60[sc] : 0) +
               (film ? films_all_made() ? 100 : (made && !chip ? (world ? 50 : kVramFilmMore[sc]) : kVramFilm[sc]) : 0);
    };
    g_side.vram_need = memory(g_set.hd, g_set.world_hd, g_set.film_hd, g_set.fps60);
    if (r) {
        g_side.title = r->label;
        const wchar_t *gpu = T(L"Effort", L"Esforço"), *mem = L"VRAM", *cpu = T(L"Processor", L"Processador");
        auto fact = [](const wchar_t *k, const std::wstring &v) { g_side.facts.push_back({k, v}); };
        auto say = [](const wchar_t *en, const wchar_t *pt) { g_side.text = T(en, pt); };
        // what an option adds to the VRAM box: the box with it on, less the box with it off
        auto adds = [&](long long on, long long off) {
            if (on - off >= 100) fact(mem, L"+" + gb(on - off));
            else fact(mem, L"+0 GB");
        };
        if (r->preset) {
            if (on_deck()) say(L"This is a Steam Deck, so its preset is the one chosen from the start: all that the Deck runs with nothing given up, and the heavier options off. Changing one of them by hand shows Custom. For the smoothest motion with a European disc, set the screen to 50 Hz (the ... button, Performance).", L"Est\u00e1s numa Steam Deck, por isso a predefini\u00e7\u00e3o dela j\u00e1 vem escolhida: tudo o que a Deck corre sem compromissos, e as op\u00e7\u00f5es mais pesadas desligadas. Mudar uma delas \u00e0 m\u00e3o mostra Personalizado. Para o movimento mais fluido com um disco europeu, p\u00f5e o ecr\u00e3 a 50 Hz (bot\u00e3o ..., Desempenho).");
            else say(L"Sets resolution, anti-aliasing, text, HD options and 60 FPS at once. The first one is picked for your screen and graphics card. Changing one by hand shows Custom.",
                L"Muda de uma vez resolução, anti-aliasing, texto, opções HD e 60 FPS. A primeira é escolhida para o teu ecrã e a tua placa. Mudar uma à mão mostra Personalizado.");
            fact(T(L"Light", L"Leve"), T(L"2x · no HD", L"2x · sem HD"));
            fact(T(L"Balanced", L"Equilibrado"), T(L"3x · HD scenery", L"3x · cenários em HD"));
            fact(T(L"Quality", L"Qualidade"), T(L"4x · all HD · 60 FPS", L"4x · tudo HD · 60 FPS"));
            fact(L"Steam Deck", T(L"2x · HD scenery", L"2x · cenários em HD"));
        } else if (r->value == &g_set.voices) {
            say(L"The voices you hear, whatever the language of the texts.\n\nEnglish: on every disc.\n\nJapanese: from the first Japanese disc (2001, SLPS-25050). What has no voice there, such as the Fayth in the temples, has only subtitles.\n\nWhile you play: F1 > Game options.",
                L"As vozes que ouves, seja qual for a língua dos textos.\n\nInglês: em todos os discos.\n\nJaponês: do primeiro disco japonês (2001, SLPS-25050). O que lá não tem voz, como os Fayth nos templos, fica só com legendas.\n\nEnquanto jogas: F1 > Opções do jogo.");
        } else if (r->toggle == &g_set.bonus_en) {
            say(L"For those who play with the Japanese voices. The scenes with the Dark Aeons came later, and only exist with English voices.\n\nOn: you hear them in English.\n\nOff: they are silent, with their subtitles.\n\nWhile you play: F1 > Game options.",
                L"Para quem joga com as vozes japonesas. As cenas dos Dark Aeons vieram depois, e só existem com vozes inglesas.\n\nLigado: ouve-las em inglês.\n\nDesligado: ficam em silêncio, com as legendas.\n\nEnquanto jogas: F1 > Opções do jogo.");
        } else if (r->texts) {
            say(L"The language of the texts, menus and subtitles. Each one is a disc with its own number, found by itself in games\\ffx and beside the disc in use.\n\nInternational (SLPS-25088) has Japanese and English: a new game asks which, and Config, in the game's menu, changes it.\n\nThe first Play with another disc builds the game for it (a few minutes, about 540 MB). After that, changing discs takes a second.",
                L"A língua dos textos, dos menus e das legendas. Cada uma é um disco com o seu número, que o launcher encontra sozinho em games\\ffx e ao lado do disco em uso.\n\nO International (SLPS-25088) tem japonês e inglês: um jogo novo pergunta qual, e Config, no menu do jogo, muda a língua.\n\nO primeiro Jogar com outro disco compila o jogo para ele (alguns minutos, cerca de 540 MB). Depois disso, trocar de disco demora um segundo.");
        } else if (r->voices_iso) {
            say(L"The image of the first Japanese Final Fantasy X (2001, SLPS-25050): only its voices are used. When it is beside your other discs, it is found by itself.",
                L"A imagem do primeiro Final Fantasy X japonês (2001, SLPS-25050): só se usam as vozes dele. Quando está ao lado dos teus outros discos, o launcher encontra-a sozinho.");
        } else if (r->copy) {
            say(L"Copies the Japanese voices from their disc to this PC, once. The films too. From then on the game reads them from here, and that disc image can be put away.\n\nThe copy is for your own use: do not share it.",
                L"Copia as vozes japonesas do disco delas para este PC, uma vez. As dos filmes também. Depois disso, o jogo usa a cópia e podes arrumar essa imagem de disco.\n\nA cópia é só para teu uso: não a partilhes.");
            fact(T(L"Disk space", L"Espaço em disco"), T(L"~1.1 GB", L"~1,1 GB"));
        } else if (r->iso) {
            say(L"The game's disc: the image in games\\ffx, or one you choose anywhere. Any of the five European discs works (PAL, SCES-50490 to SCES-50494: English, French, German, Italian or Spanish). The Japanese International one too (SLPS-25088: Japanese or English).",
                L"O disco do jogo: a imagem em games\\ffx, ou uma que escolhas noutro sítio. Funciona qualquer um dos cinco discos europeus (PAL, SCES-50490 a SCES-50494: inglês, francês, alemão, italiano ou espanhol). O japonês International também (SLPS-25088: japonês ou inglês).");
        } else if (r->cheats) {
            say(L"Double AP, AP for the whole party, double gil, and three for the hardest side quests:\n\n- Lightning (Thunder Plains): the character dodges each bolt by himself, and the game counts them as always.\n- Butterflies (Macalania): the clock stands still.\n- Chocobo training (Calm Lands): birds and balls go through you.\n\nWith any of them on, the achievements count as casual.",
                L"AP a dobrar, AP para toda a equipa, gil a dobrar, e três para os minijogos mais difíceis:\n\n- Raios (Thunder Plains): a personagem desvia-se de cada raio sozinha, e o jogo conta-os como sempre.\n- Borboletas (Macalania): o relógio fica parado.\n- Treino do chocobo (Calm Lands): os pássaros e as bolas passam por ti sem te acertar.\n\nCom algum ligado, as conquistas contam como casuais.");
        } else if (r->controls) {
            say(L"The keyboard keys for each button of the controller. A controller works as it is.",
                L"As teclas do teclado para cada botão do comando. Um comando funciona tal como está.");
        } else if (r->scenery) {
            say(L"Reads every painted background of the game from your disc and makes them all sharper now, so none has to be made while you play. A fast graphics card does not need this: it makes them as each room appears. With HD scenery on, at 2x or more.",
                L"Lê do teu disco todos os fundos pintados do jogo e faz já as versões mais nítidas, para nenhuma ter de ser feita enquanto jogas. Uma placa gráfica rápida não precisa disto: faz os cenários no momento em que cada sala aparece. Com os Cenários em HD ligados, a partir de 2x.");
            fact(T(L"Disk space", L"Espaço em disco"), scenery_kind() == 2 ? L"~0.5 GB" : L"~2 GB");
            if (scenery_made().count) fact(T(L"Made so far", L"Já feitos"), std::to_wstring(scenery_made().count) + L" (" + gb(static_cast<long long>(scenery_made().mb)) + L")");
        } else if (r->films) {
            say(L"Reads every film of the game from your disc, cleans each picture and makes it four times as large, and keeps them on this PC. Then they play in HD from their first picture, at any resolution, and the graphics card has almost nothing to do. For any dedicated graphics card.",
                L"L\u00ea do teu disco todos os filmes do jogo, limpa e aumenta quatro vezes cada imagem, e guarda-os neste PC. Depois passam em HD desde a primeira imagem, em qualquer resolu\u00e7\u00e3o, e a placa gr\u00e1fica quase n\u00e3o tem trabalho. Para qualquer placa gr\u00e1fica dedicada.");
            fact(T(L"Disk space", L"Espaço em disco"), L"~7 GB");
            if (films_made().count) fact(T(L"Made so far", L"Já feitos"), gb(static_cast<long long>(films_made().mb)));
        } else if (r->toggle == &g_set.mods) {
            say(L"Pictures made by players in the place of the game's own: textures, menus, letters. Only what is drawn changes: the game, your saves and the achievements stay the same. Off, you see the game exactly as it came.\n\nTexture packs made for PCSX2 work here as they are. Mods made for the HD Remaster do not.",
                L"Imagens feitas por jogadores no lugar das do jogo: texturas, menus, letras. Só muda o que se vê: o jogo, os teus saves e as conquistas ficam iguais. Desligado, vês o jogo tal como veio.\n\nOs packs de texturas feitos para o PCSX2 funcionam aqui tal como estão. Os mods feitos para o HD Remaster não.");
        } else if (r->mod) {
            const Mod &m = g_mods[static_cast<size_t>(r->mod - 1)];
            g_side.text = m.about;
            if (!m.pictures) g_side.text += (m.about.empty() ? L"" : L"\n\n") + std::wstring(T(L"This folder has no picture with a name this game knows. Mods made for the HD Remaster do not work here.", L"Esta pasta não tem nenhuma imagem com um nome que este jogo conheça. Os mods feitos para o HD Remaster não funcionam aqui."));
            else if (g_mods.size() > 1) g_side.text += (m.about.empty() ? L"" : L"\n\n") + std::wstring(T(L"When two mods change the same picture, the one higher in the list is used. The order is that of the names of the folders.", L"Quando dois mods mudam a mesma imagem, usa-se a do que está mais acima na lista. A ordem é a dos nomes das pastas."));
            if (!m.by.empty()) fact(T(L"Author", L"Autor"), m.by);
            if (m.pictures) fact(T(L"Pictures", L"Imagens"), std::to_wstring(m.pictures) + (m.pictures >= kMostPictures ? L"+" : L""));
        } else if (r->steam == 1) {
            say(L"Go on here from a save of FINAL FANTASY X/X-2 HD Remaster on Steam: its saves are put on this game's memory card, and you load them in the game's own menu.\n\nNo save on the card is lost: what is written over is copied first, to savefiles\\ffx.steam-backups.",
                L"Continua aqui um save do FINAL FANTASY X/X-2 HD Remaster da Steam: os saves dele passam para o cartão de memória deste jogo, e carregas neles no menu do próprio jogo.\n\nNenhum save do cartão se perde: o que for substituído é copiado antes, para savefiles\\ffx.steam-backups.");
        } else if (r->steam == 2) {
            say(L"Go on in the Steam version from where you are here. A save that came from there goes back to its own file, a new one gets a file of its own.\n\nWhat is written over is copied first, to savefiles\\ffx.steam-backups. The Steam game must be closed.",
                L"Continua na versão Steam a partir de onde estás aqui. Um save que veio de lá volta ao seu ficheiro, um novo recebe um ficheiro só dele.\n\nO que for substituído é copiado antes, para savefiles\\ffx.steam-backups. O jogo da Steam tem de estar fechado.");
        } else if (r->steam == 3) {
            say(L"Where the Steam version keeps its saves. It is found by itself in your Documents; choose it only when they are somewhere else, or to use the saves of another PC.\n\nThe folder is called FINAL FANTASY X and has files like ffx_001 in it.",
                L"Onde a versão Steam guarda os saves. É encontrada sozinha nos teus Documentos; escolhe-a só se estiverem noutro sítio, ou para usar os saves de outro PC.\n\nA pasta chama-se FINAL FANTASY X e tem ficheiros como ffx_001.");
        } else if (r->steam == 4) {
            say(L"When you went on from the same save in both games: keep both, or only the one saved last.", L"Quando continuaste o mesmo save nos dois jogos: ficam os dois, ou só o último a ser gravado.");
        } else if (r->mods_folder) {
            say(L"Opens the folder of the mods. Put each one in a folder of its own there and it shows up in this list. To take one out, delete its folder.\n\nREADME.txt, in that folder, explains how to make a mod.",
                L"Abre a pasta dos mods. Põe lá cada um numa pasta só dele e aparece nesta lista. Para tirar um, apaga a pasta dele.\n\nO README.txt, nessa pasta, explica como se faz um mod.");
        } else if (r->folder) {
            say(L"A folder with an HD texture pack (the one with textures_index.tsv): the game's textures are replaced by sharper ones.",
                L"Uma pasta com um pack de texturas HD (a que tem o textures_index.tsv): as texturas do jogo são trocadas por outras mais nítidas.");
            fact(gpu, cost_word(1));
            fact(mem, T(L"+ about the pack's size", L"+ mais ou menos o tamanho do pack"));
        } else if (r->value == &g_set.volume) {
            say(L"The game's sound, from 0 to 100%.", L"O som do jogo, de 0 a 100%.");
        } else if (r->value == &g_set.res) {
            say(L"How many times the PS2's resolution. Each step up asks 2 to 4 times more of the card. Auto: by the screen and the card, and a step lower if it does not keep up.",
                L"Quantas vezes a resolução da PS2. Cada passo acima pede 2 a 4 vezes mais à placa. Auto: pelo ecrã e pela placa, e um passo abaixo se ela não acompanhar.");
            fact(gpu, cost_word(weight_of(*r, g_set.res)));
            fact(mem, L"~" + gb(kVramGame[sc]) + T(L" at ", L" a ") + std::to_wstring(sc) + L"x");
        } else if (r->value == &g_set.aa) {
            say(L"Smooths the jagged stairs along the edges. SMAA is the cleanest, FXAA a little lighter; the temporal ones also smooth motion but soften the picture.",
                L"Alisa os degraus ao longo dos contornos. O SMAA é o mais limpo e o FXAA um pouco mais leve; os temporais alisam também o movimento, mas desfocam a imagem.");
            fact(gpu, std::wstring(cost_word(1)) + T(L" (SMAA ~5%)", L" (SMAA ~5%)"));
        } else if (r->value == &g_set.shape) {
            say(L"16:9 and 16:10 show more of the scenery at the sides, with nothing stretched: pick your screen's own (16:10 is the Steam Deck's, and many laptops'). 4:3 keeps the original shape, with bars at the sides. Stretch fills the window.",
                L"16:9 e 16:10 mostram mais cenário dos lados, sem nada esticado: escolhe a do teu ecrã (16:10 é a da Steam Deck e a de muitos portáteis). 4:3 mantém o formato original, com barras dos lados. Esticar enche a janela.");
            fact(gpu, cost_word(0));
        } else if (r->value == &g_set.text) {
            say(L"How the 2D art (text, menus, the battle HUD) is drawn bigger. Sharpest is the clearest.",
                L"Como a arte 2D (texto, menus, o HUD das batalhas) é desenhada maior. Muito nítido é o mais claro.");
            fact(gpu, cost_word(0));
        } else if (r->value == &g_set.api) {
            say(L"How the game talks to the graphics card. Vulkan is the default; if the picture shows a problem, try Direct3D 12.",
                L"Como o jogo fala com a placa gráfica. Vulkan é o normal; se a imagem tiver algum problema, experimenta Direct3D 12.");
            fact(gpu, T(L"The same", L"Igual"));
        } else if (r->value == &g_set.gpu) {
            say(L"Which graphics card draws the game. Auto takes the fastest one (on a laptop, the dedicated card). Choose one by hand only if the game went to the wrong card.",
                L"Que placa gráfica desenha o jogo. Automática usa a mais rápida (num portátil, a dedicada). Escolhe uma à mão só se o jogo foi para a placa errada.");
        } else if (r->value == &g_set.icons) {
            say(L"The button pictures in the game's prompts. Auto follows what you are using: the controller's buttons, or your own keys on the keyboard. With an HD option on, the PlayStation ones are drawn in HD too.",
                L"Os desenhos dos bot\u00f5es nas indica\u00e7\u00f5es do jogo. Auto segue o que estiveres a usar: os bot\u00f5es do comando, ou as tuas teclas no teclado. Com uma op\u00e7\u00e3o HD ligada, os da PlayStation tamb\u00e9m ficam em HD.");
        } else if (r->toggle == &g_set.nintendo) {
            say(L"With a Nintendo controller: on, A (at the right) confirms, B cancels and X opens the menu, as in the game's Switch version. Off, the button at the bottom confirms, as on a PlayStation controller.",
                L"Com um comando Nintendo: ligada, o A (à direita) confirma, o B cancela e o X abre o menu, como na versão Switch do jogo. Desligada, confirma o botão de baixo, como num comando PlayStation.");
        } else if (r->toggle == &g_set.fullscreen) {
            say(L"The game fills the screen; off, it opens in a window. F11 switches while you play.",
                L"O jogo ocupa o ecrã inteiro; desligado, abre numa janela. F11 muda durante o jogo.");
            fact(gpu, cost_word(0));
        } else if (r->toggle == &g_set.hd) {
            say(L"The painted backgrounds and crowds made sharper on this PC, from your own game. A fast graphics card makes them as the room appears; on others each one is made the first time you see it (a few seconds) and kept. From 2x up; where an HD texture pack has a picture, the pack's is used.",
                L"Os fundos pintados e o público mais nítidos, feitos neste PC a partir do teu jogo. Uma placa gráfica rápida faz os cenários no momento em que a sala aparece; nas outras, cada um é feito na primeira vez que o vês (uns segundos) e fica guardado. A partir de 2x; onde um pack HD tem imagem, fica a do pack.");
            fact(gpu, T(L"Little, as rooms open", L"Pouco, ao abrir salas"));
            if (sc >= 2) adds(memory(true, g_set.world_hd, g_set.film_hd, g_set.fps60), memory(false, g_set.world_hd, g_set.film_hd, g_set.fps60));
        } else if (r->toggle == &g_set.world_hd) {
            say(L"The textures of the 3D world (characters, floors, walls, objects) and of the menus (faces, windows, icons) made sharper on this PC while you play, from your own game. With a fast graphics card they are ready as a room opens (the dark screen can last up to 0.8 s longer); with a middle one they come in little by little, in its first seconds; a slow one cannot make them. From 2x up; where an HD texture pack has a picture, the pack's is used.",
                L"As texturas do mundo 3D (personagens, chão, paredes, objetos) e dos menus (caras, janelas, ícones) mais nítidas, feitas neste PC enquanto jogas, a partir do teu jogo. Numa placa gráfica rápida já lá estão quando a sala abre (o ecrã escuro pode durar até 0,8 s a mais); numa média vão aparecendo aos poucos, nos primeiros segundos; uma lenta não as consegue fazer. A partir de 2x; onde um pack HD tem imagem, fica a do pack.");
            fact(gpu, T(L"Some, as rooms open", L"Algum, ao abrir salas"));
            if (sc >= 2) adds(memory(true, true, g_set.film_hd, g_set.fps60), memory(g_set.hd, false, g_set.film_hd, g_set.fps60));
        } else if (r->toggle == &g_set.film_hd) {
            say(L"The films on the disc are small (640 x 416), with compression noise and stripes where something moves. With this on, the graphics card cleans each picture and makes it larger while the film plays: four times on a very fast card (RTX 4090), twice on other dedicated ones. Made beforehand (All the HD films at once), four times on any of them. On integrated graphics they stay as they are.",
                L"Os filmes do disco s\u00e3o pequenos (640 x 416), com ru\u00eddo da compress\u00e3o e riscas onde algo se mexe. Com isto ligado, a placa gr\u00e1fica limpa e aumenta cada imagem enquanto o filme passa: quatro vezes numa muito r\u00e1pida (RTX 4090), duas noutras dedicadas. Feitos de uma vez (Preparar todos os filmes em HD), quatro em qualquer uma delas. Numa gr\u00e1fica integrada ficam como est\u00e3o.");
            fact(gpu, films_all_made() ? cost_word(1) : T(L"A lot, only in films", L"Muito, só nos filmes"));
            adds(memory(g_set.hd, g_set.world_hd, true, g_set.fps60), memory(g_set.hd, g_set.world_hd, false, g_set.fps60));
        } else if (r->value == &g_set.letters) {
            say(L"PS2: the game's own. HD: drawn again, sharp at 2x and up. HD, slim: narrower, as in version 1.0.13. Until you choose, HD comes with any of the HD options.",
                L"PS2: as do jogo. HD: desenhadas de novo, nítidas a partir de 2x. HD finas: mais estreitas, como na versão 1.0.13. Enquanto não escolheres, vêm em HD com qualquer opção HD.");
            fact(gpu, cost_word(0));
        } else if (r->toggle == &g_set.detail) {
            say(L"The last step brings out the detail inside the textures (walls, clothes, the ground), without halos around the edges.",
                L"O último passo realça o detalhe dentro das texturas (paredes, roupa, o chão), sem halos à volta dos contornos.");
            fact(gpu, cost_word(1));
        } else if (r->value == &g_set.distant) {
            say(L"Smooth: a texture seen small, like a floor running into the distance, is read at four places and averaged, so its pattern does not shimmer. Normal reads it once, like the console.",
                L"Suaves: uma textura vista pequena, como um chão que se perde ao longe, é lida em quatro sítios e a média tira-lhe o tremido. Normais: lida uma vez, como na consola.");
            fact(gpu, cost_word(g_set.distant ? 1 : 0));
        } else if (r->value == &g_set.vsync) {
            say(L"Only whole pictures go to the screen, at its own pace.\n\nAuto: on, but off on graphics cards that would make the game wait for the screen (AMD in Windows).\n\nOff: the least delay, but the picture may look cut when it moves (tearing).",
                L"Só vão imagens inteiras para o ecrã, ao ritmo dele.\n\nAuto: ligado, menos nas placas gráficas que fariam o jogo esperar pelo ecrã (AMD em Windows).\n\nDesligado: o menor atraso, mas a imagem pode parecer cortada quando mexe (tearing).");
            fact(gpu, cost_word(0));
        } else if (r->toggle == &g_set.fps) {
            say(L"A box in the corner with the pictures a second and the time of each one.",
                L"Uma caixa no canto com as imagens por segundo e o tempo de cada uma.");
            fact(gpu, cost_word(0));
        } else if (r->toggle == &g_set.vram) {
            say(L"A line in the corner with the video memory in use: the game's and the graphics card's. Under the FPS box when that is on.",
                L"Uma linha no canto com a memória de vídeo em uso: a do jogo e a da placa gráfica. Por baixo da caixa dos FPS quando esta está ligada.");
            fact(gpu, cost_word(0));
#ifdef FFX_PAL
        } else if (r->rate && ntsc_disc()) {
            say(L"60 Hz: the original, 30 pictures a second.\n\n60 FPS: new pictures between the game's.\n+ Smoother motion\n+ Same speed, sound and dialogues\n− About 2x the work for the graphics card\n− Almost complete: small glitches may still appear",
                L"60 Hz: o original, 30 imagens por segundo.\n\n60 FPS: imagens novas entre as do jogo.\n+ Movimento mais fluido\n+ Mesma velocidade, som e diálogos\n− Cerca do dobro do trabalho para a placa\n− Quase completo: ainda podem aparecer pequenas falhas");
            fact(gpu, cost_word(weight_of(*r, g_set.rate)));
            fact(cpu, cost_word(g_set.rate == 1 ? 2 : 0));
            if (g_set.rate == 1 && kVram60[sc] >= 100) fact(mem, L"+" + gb(kVram60[sc]));
        } else if (r->rate) {
            say(L"50 Hz: the original.\n\n60 FPS: new pictures between the game's.\n+ Smoother motion\n+ Same speed, sound and dialogues\n\u2212 About 2x the work for the graphics card\n\u2212 Almost complete: small glitches may still appear\n\n60 Hz: the whole game 20% faster, like the American version.\n+ Even motion on a 60 Hz screen\n+ Light on the graphics card\n\u2212 Dialogues can get out of sync",   // what is good and bad about each (the user's request, 25/12)
                L"50 Hz: o original.\n\n60 FPS: imagens novas entre as do jogo.\n+ Movimento mais fluido\n+ Mesma velocidade, som e diálogos\n\u2212 Cerca do dobro do trabalho para a placa\n\u2212 Quase completo: ainda podem aparecer pequenas falhas\n\n60 Hz: o jogo inteiro 20% mais rápido, como a versão americana.\n+ Movimento certo num ecrã de 60 Hz\n+ Leve para a placa gráfica\n\u2212 Os diálogos podem ficar dessincronizados");
            fact(gpu, cost_word(weight_of(*r, g_set.rate)));   // (60 Hz: 30 pictures a second and not 25; "+20%" read as a fifth of the card, the user, 25/12)
            fact(cpu, cost_word(g_set.rate == 1 ? 2 : g_set.rate == 2 ? 1 : 0));
            if (g_set.rate == 1 && kVram60[sc] >= 100) fact(mem, L"+" + gb(kVram60[sc]));
#endif
        } else if (r->toggle == &g_set.film_skip) {
            say(L"While a film plays, press Triangle (Y, or its key) twice to skip it. Nothing shows on the film until the first press. Off: films always play to the end. Tutorials can be skipped either way.",
                L"Enquanto um filme corre, carrega duas vezes no Triângulo (Y, ou a tecla dele) para o saltar. Nada aparece no filme até à primeira vez. Desligado: os filmes passam sempre até ao fim. Os tutoriais podem ser saltados à mesma.");
        } else if (r->toggle == &g_set.no_battles) {
            say(L"Walk around without being stopped, as with an armour that has No Encounters. The battles of the story stay, and the achievements are not affected.\n\nWhile you play, press R3 (the right stick) to turn it on or off.",
                L"Andas sem seres interrompido, como com uma armadura com No Encounters. As lutas da história ficam e as conquistas não são afetadas.\n\nDurante o jogo, carrega no R3 (o analógico direito) para ligar ou desligar.");
        } else if (r->toggle == &g_set.albhed_text) {
            say(L"The Al Bhed lines are shown translated, in pink, as if you had all 26 Primers. Your save keeps only the ones you found.",
                L"As falas em Al Bhed aparecem traduzidas, a cor-de-rosa, como se tivesses os 26 Primers. O teu save guarda só os que encontraste.");
        } else if (r->toggle == &g_set.refresh_note) {
            say(L"At the start, a tip when the screen is at 60 Hz and the game at 50 Hz (one picture in five shows twice).",
                L"No arranque, um aviso quando o ecrã está a 60 Hz e o jogo a 50 Hz (uma imagem em cada cinco aparece duas vezes).");
        } else {   // the Picture look
            say(L"How the game's pictures are drawn bigger. Sharp: clean edges. Pixel by pixel: the original pixels, blocky. Soft: smooth, a little blurry.",
                L"Como as imagens do jogo são desenhadas maiores. Nítida: contornos limpos. Pixel a pixel: os pixels originais, aos quadrados. Suave: lisa, um pouco desfocada.");
            fact(gpu, cost_word(0));
        }
    }
    if (g_tab != 1) return;
    wchar_t b[320];
    int from = 0;
    double from_ms = 0;
    const int best = advised_scale(p, from, from_ms);
    const int chosen = kScales[scale_index()];
    const std::wstring card = short_card(!p.card.empty() ? p.card : !dx_name.empty() ? dx_name : std::wstring(T(L"graphics card", L"placa gráfica")));
    if (!best) {
        std::swprintf(b, 320, T(L"Recommended for this PC: %dx. After a while of play, this says what your %ls keeps up with.",
                                L"Recomendado para este PC: %dx. Depois de jogares um pouco, aqui aparece o que a tua %ls aguenta."), kScales[auto_scale()], card.c_str());
    } else if (chosen <= best) {
        std::swprintf(b, 320, T(L"%dx fits your %ls (at %dx: %.0f ms a picture in the heavy scenes).",
                                L"%dx serve a tua %ls (a %dx: %.0f ms por imagem nas cenas pesadas)."), chosen, card.c_str(), from, from_ms);
    } else {
        std::swprintf(b, 320, T(L"Recommended for your %ls: %dx (at %dx: %.0f ms a picture in the heavy scenes; the limit is %.0f ms).",
                                L"Recomendado para a tua %ls: %dx (a %dx: %.0f ms por imagem nas cenas pesadas; o limite é %.0f ms)."),
                      card.c_str(), best, from, from_ms, 1000.0 / p.rate);
    }
    g_side.advice = b;
}

static const int kW = 1060;     // the settings (left) and the sidebar (right; 780 until 20/12)
static const int kSideW = 300;
static const int kTabsH = 48;   // the tab bar above the settings
static const int kBodyH = 408;   // the settings of a tab, and the box beside them: the window keeps its height whatever a tab holds
static const wchar_t *preset_label(int p) {
    return preset_text(p);
}
static int row_height() { return std::min(44, kBodyH / std::max(1, static_cast<int>(most_rows()))); }
static int window_height() { return 106 + kTabsH + kBodyH + 16 + 112; }
static float g_scale = 1.0f;
static int S(float v) { return static_cast<int>(v * g_scale + 0.5f); }

// hit areas, in client pixels: rows (arrows and the row), buttons
struct Hit { RECT r; int id; };   // id: 100+row*4 (+2 the row), 900 play, 901 compile, 902 defaults, 903 cancel, 1999 outside an open list, 2000+ its choices
static std::vector<Hit> g_hits;

// ---- drawing only what changed (the user's report, 26/12: a little slow under the mouse). Going from one row to the next drew the whole window again, its background and all: 13 to 18 ms on a fast PC, a
// refresh of its screen or more. Now the window is kept in a picture of its own, the background in another, and the mouse has only the two rows and the box beside them drawn again.
struct Layer {   // a picture as large as the window
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    int w = 0, h = 0;
    bool fit(HDC like, int W, int H) {   // true: a new one, with nothing in it yet
        if (dc && w == W && h == H) return false;
        if (dc) SelectObject(dc, old), DeleteObject(bmp), DeleteDC(dc);
        dc = CreateCompatibleDC(like), bmp = CreateCompatibleBitmap(like, W, H), old = SelectObject(dc, bmp), w = W, h = H;
        return true;
    }
};
static Layer g_back, g_sky;
static std::vector<RECT> g_parts;   // the parts being drawn again; empty: all of the window
static RECT g_box{};                // the box beside the settings (what the one under the mouse does, and its comparison)
static bool skip(float x, float y, float w, float h, float more = 2) {   // nothing of it is in those parts
    for (const RECT &r : g_parts)
        if (x - more < static_cast<float>(r.right) && x + w + more > static_cast<float>(r.left) && y - more < static_cast<float>(r.bottom) && y + h + more > static_cast<float>(r.top)) return false;
    return !g_parts.empty();
}

static gp::Color rgba(int r, int g, int b, int a = 255) { return gp::Color(static_cast<BYTE>(a), static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b)); }
static void round_rect(gp::GraphicsPath &p, float x, float y, float w, float h, float r) {
    p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    p.CloseFigure();
}
static void fill_round(gp::Graphics &g, float x, float y, float w, float h, float r, const gp::Color &c) {
    if (skip(x, y, w, h)) return;
    gp::GraphicsPath p;
    round_rect(p, x, y, w, h, r);
    gp::SolidBrush b(c);
    g.FillPath(&b, &p);
}
static void line_round(gp::Graphics &g, float x, float y, float w, float h, float r, const gp::Color &c, float width = 1.0f) {
    if (skip(x, y, w, h, 2 + width)) return;
    gp::GraphicsPath p;
    round_rect(p, x, y, w, h, r);
    gp::Pen pen(c, width);
    g.DrawPath(&pen, &p);
}
// Japanese (27/12) in letters of its own, a part of M PLUS 1p with the characters the texts use (assets\fonts): Segoe UI has none, and what Windows puts in their
// place depends on the PC (Proton has nothing to put). Everything is in them while the launcher is in Japanese, and the language's own name in the list always.
static const wchar_t kJapanese[] = L"Recomp Sans JP";
static std::wstring fonts_folder() { return g_dir + L"\\assets\\fonts"; }
static const wchar_t *face_of(const wchar_t *s, const wchar_t *family = L"Segoe UI") {
    if (*s == 0x2713 || !std::wcscmp(family, L"Segoe UI Light")) return family;   // (the tick; the game's name)
    if (g_lang == 6) return kJapanese;
    for (const wchar_t *c = s; *c; ++c) if (*c >= 0x3000) return kJapanese;
    return family;
}
static const gp::FontFamily &japanese_family() {
    static gp::PrivateFontCollection *const files = new gp::PrivateFontCollection;
    static gp::FontFamily *const family = [] {
        const bool here = files->AddFontFile((fonts_folder() + L"\\ja-regular.ttf").c_str()) == gp::Ok && files->AddFontFile((fonts_folder() + L"\\ja-bold.ttf").c_str()) == gp::Ok;
        gp::FontFamily *f = here ? new gp::FontFamily(kJapanese, files) : nullptr;
        if (f && f->IsAvailable()) return f;
        delete f;
        return new gp::FontFamily(L"Yu Gothic UI");   // (the files are not here: Windows' own)
    }();
    return *family;
}
static const gp::Font &font_of(const wchar_t *family, float size, int style) {   // (a dozen or two; made once, looked up by name each time before)
    struct Kept { std::wstring family; float size; int style; const gp::Font *font; };
    static std::vector<Kept> kept;
    for (const Kept &k : kept)
        if (k.size == size && k.style == style && k.family == family) return *k.font;
    if (!std::wcscmp(family, kJapanese)) {
        kept.push_back({family, size, style, new gp::Font(&japanese_family(), size, style, gp::UnitPixel)});
        return *kept.back().font;
    }
    const gp::FontFamily ff(family);
    kept.push_back({family, size, style, new gp::Font(&ff, size, style, gp::UnitPixel)});
    return *kept.back().font;
}
static void text(gp::Graphics &g, const wchar_t *s, float x, float y, float w, float h, float size, const gp::Color &c, int style = gp::FontStyleRegular,
                 gp::StringAlignment align = gp::StringAlignmentNear, const wchar_t *family = L"Segoe UI") {
    if (skip(x, y, w, h, size)) return;
    const gp::Font &font = font_of(face_of(s, family), size, style);
    gp::SolidBrush b(c);
    gp::StringFormat fmt;
    fmt.SetAlignment(align);
    fmt.SetLineAlignment(gp::StringAlignmentCenter);
    fmt.SetFormatFlags(gp::StringFormatFlagsNoWrap);
    fmt.SetTrimming(gp::StringTrimmingEllipsisCharacter);
    g.DrawString(s, -1, &font, gp::RectF(x, y, w, h), &fmt, &b);
}
static float text_width(gp::Graphics &g, const wchar_t *s, float size, int style) {
    gp::RectF out;
    g.MeasureString(s, -1, &font_of(face_of(s), size, style), gp::PointF(0, 0), &out);
    return out.Width;
}
// text over several lines in a column w wide: returns the height it took
static float wrap_text(gp::Graphics &g, const wchar_t *s, float x, float y, float w, float size, const gp::Color &c, int style = gp::FontStyleRegular) {
    const gp::Font &font = font_of(face_of(s), size, style);
    gp::SolidBrush b(c);
    gp::StringFormat fmt;
    fmt.SetTrimming(gp::StringTrimmingWord);
    gp::RectF out;
    g.MeasureString(s, -1, &font, gp::RectF(0, 0, w, 10000.0f), &fmt, &out);
    if (!skip(x, y, w, out.Height + 1, size)) g.DrawString(s, -1, &font, gp::RectF(x, y, w, out.Height + 1), &fmt, &b);
    return out.Height;
}

static const gp::Color kBgTop = rgba(14, 18, 30), kBgBottom = rgba(6, 8, 13), kPanel = rgba(255, 255, 255, 10), kLine = rgba(255, 255, 255, 26),
                       kTitle = rgba(246, 247, 250), kText = rgba(214, 219, 230), kDim = rgba(128, 136, 156), kAccent = rgba(242, 193, 78),
                       kAccentSoft = rgba(242, 193, 78, 34), kValue = rgba(250, 216, 140), kDark = rgba(20, 16, 8), kDanger = rgba(255, 110, 110),
                       kGood = rgba(120, 214, 150);

// the flags (the language list, top right): the United Kingdom for English, Portugal for Portuguese, France, Spain, Germany, Italy, Japan
static void flag_uk(gp::Graphics &g, float x, float y, float w, float h) {
    gp::SolidBrush blue(rgba(1, 33, 105));
    g.FillRectangle(&blue, x, y, w, h);
    gp::Pen white_d(rgba(255, 255, 255), h * 0.2f), red_d(rgba(200, 16, 46), h * 0.07f);
    g.DrawLine(&white_d, x, y, x + w, y + h);
    g.DrawLine(&white_d, x + w, y, x, y + h);
    g.DrawLine(&red_d, x, y, x + w, y + h);
    g.DrawLine(&red_d, x + w, y, x, y + h);
    gp::SolidBrush white(rgba(255, 255, 255)), red(rgba(200, 16, 46));
    const float c = h / 3.0f, r = h / 5.0f;
    g.FillRectangle(&white, x, y + (h - c) / 2, w, c);
    g.FillRectangle(&white, x + (w - c) / 2, y, c, h);
    g.FillRectangle(&red, x, y + (h - r) / 2, w, r);
    g.FillRectangle(&red, x + (w - r) / 2, y, r, h);
}
static void flag_pt(gp::Graphics &g, float x, float y, float w, float h) {
    gp::SolidBrush green(rgba(0, 102, 0)), red(rgba(255, 0, 0)), yellow(rgba(255, 221, 0)), white(rgba(255, 255, 255)), red_shield(rgba(214, 0, 0));
    g.FillRectangle(&green, x, y, w * 0.4f, h);
    g.FillRectangle(&red, x + w * 0.4f, y, w * 0.6f, h);
    const float cx = x + w * 0.4f, cy = y + h / 2, rr = h * 0.3f;
    g.FillEllipse(&yellow, cx - rr, cy - rr, 2 * rr, 2 * rr);
    const float sw = rr * 1.05f, sh = rr * 1.25f;
    g.FillRectangle(&red_shield, cx - sw / 2, cy - sh / 2, sw, sh);
    g.FillRectangle(&white, cx - sw * 0.3f, cy - sh * 0.3f, sw * 0.6f, sh * 0.6f);
}
static void flag_stripes(gp::Graphics &g, float x, float y, float w, float h, bool vertical, const gp::Color &a, const gp::Color &b, const gp::Color &c,
                         float first = 1.0f / 3, float second = 1.0f / 3) {   // three stripes: France (vertical), Germany; Spain 1:2:1
    gp::SolidBrush ba(a), bb(b), bc(c);
    if (vertical) {
        g.FillRectangle(&ba, x, y, w * first, h);
        g.FillRectangle(&bb, x + w * first, y, w * second, h);
        g.FillRectangle(&bc, x + w * (first + second), y, w * (1 - first - second), h);
    } else {
        g.FillRectangle(&ba, x, y, w, h * first);
        g.FillRectangle(&bb, x, y + h * first, w, h * second);
        g.FillRectangle(&bc, x, y + h * (first + second), w, h * (1 - first - second));
    }
}
static void draw_flag(gp::Graphics &g, int lang, float x, float y, float w, float h, bool chosen, bool hover) {
    if (skip(x, y, w, h, 5)) return;
    gp::GraphicsPath clip;
    round_rect(clip, x, y, w, h, h * 0.18f);
    const gp::GraphicsState was = g.Save();   // (inside the parts being drawn)
    g.SetClip(&clip, gp::CombineModeIntersect);
    if (lang == 1) flag_pt(g, x, y, w, h);
    else if (lang == 2) flag_stripes(g, x, y, w, h, true, rgba(0, 85, 164), rgba(255, 255, 255), rgba(239, 65, 53));
    else if (lang == 3) flag_stripes(g, x, y, w, h, false, rgba(170, 21, 27), rgba(241, 191, 0), rgba(170, 21, 27), 0.25f, 0.5f);
    else if (lang == 4) flag_stripes(g, x, y, w, h, false, rgba(0, 0, 0), rgba(221, 0, 0), rgba(255, 206, 0));
    else if (lang == 5) flag_stripes(g, x, y, w, h, true, rgba(0, 146, 70), rgba(255, 255, 255), rgba(206, 43, 55));
    else if (lang == 6) {
        gp::SolidBrush white(rgba(255, 255, 255)), red(rgba(188, 0, 45));
        g.FillRectangle(&white, x, y, w, h);
        g.FillEllipse(&red, x + w / 2 - h * 0.3f, y + h * 0.2f, h * 0.6f, h * 0.6f);
    } else flag_uk(g, x, y, w, h);
    if (!chosen) {
        gp::SolidBrush dim(rgba(6, 8, 13, hover ? 70 : 150));
        g.FillRectangle(&dim, x, y, w, h);
    }
    g.Restore(was);
    line_round(g, x - 1.5f, y - 1.5f, w + 3, h + 3, h * 0.22f, chosen ? kAccent : rgba(255, 255, 255, hover ? 90 : 40), chosen ? 1.6f : 1.0f);
}

// The four face buttons of a layout, small and round, ending at `right` (as the quick menu draws them): PlayStation's green triangle, red
// circle, blue cross and pink square; Xbox's Y, B, A and X in their colours; Nintendo's X, A, B and Y in white. For the "Button icons" row and its
// list. layout: 0 PlayStation, 1 Xbox, 2 Nintendo, 3 the keyboard (a small one).
static void pad_glyphs(gp::Graphics &g, float right, float cy, float d, int layout) {
    if (skip(right - 5 * d, cy - d, 5 * d, 2 * d)) return;
    if (layout == 3) {
        const float w = d * 2.0f, h = d * 1.1f, x = right - w, y = cy - h / 2, k = w / 12.5f;
        fill_round(g, x, y, w, h, d * 0.18f, rgba(24, 26, 31));
        line_round(g, x, y, w, h, d * 0.18f, rgba(150, 156, 168));
        gp::SolidBrush key(rgba(236, 238, 242));
        for (int r = 0; r < 2; ++r) for (int c = 0; c < 6; ++c) g.FillRectangle(&key, x + k * (1.05f + static_cast<float>(c) * 1.82f), y + h * (0.2f + 0.24f * static_cast<float>(r)), k * 1.2f, h * 0.14f);
        g.FillRectangle(&key, x + k * 3.2f, y + h * 0.68f, k * 6.2f, h * 0.14f);
        return;
    }
    static const gp::Color kPs[4] = {rgba(64, 226, 160), rgba(255, 102, 102), rgba(124, 178, 232), rgba(255, 105, 248)};
    static const gp::Color kXb[4] = {rgba(242, 194, 27), rgba(225, 55, 47), rgba(96, 190, 43), rgba(47, 127, 214)};
    static const wchar_t *const kLetters[2][4] = {{L"Y", L"B", L"A", L"X"}, {L"X", L"A", L"B", L"Y"}};
    const float gap = d * 0.25f;
    float x = right - 4 * d - 3 * gap;
    gp::SolidBrush body(rgba(24, 26, 31));
    gp::Pen rim(rgba(110, 116, 128), std::max(1.0f, d / 18.0f));
    for (int k = 0; k < 4; ++k, x += d + gap) {
        g.FillEllipse(&body, x, cy - d / 2, d, d);
        g.DrawEllipse(&rim, x, cy - d / 2, d, d);
        const float cx = x + d / 2, s = d * 0.27f;
        if (layout) {
            text(g, kLetters[layout - 1][k], x, cy - d / 2, d, d, d * 0.62f, layout == 2 ? rgba(236, 238, 242) : kXb[k], gp::FontStyleBold, gp::StringAlignmentCenter);
            continue;
        }
        gp::Pen pen(kPs[k], d * 0.13f);
        pen.SetLineJoin(gp::LineJoinRound);
        pen.SetStartCap(gp::LineCapRound);
        pen.SetEndCap(gp::LineCapRound);
        if (k == 0) {
            const gp::PointF tri[3] = {{cx, cy - s * 1.05f}, {cx - s, cy + s * 0.7f}, {cx + s, cy + s * 0.7f}};
            g.DrawPolygon(&pen, tri, 3);
        } else if (k == 1) {
            g.DrawEllipse(&pen, cx - s, cy - s, 2 * s, 2 * s);
        } else if (k == 2) {
            g.DrawLine(&pen, cx - s, cy - s, cx + s, cy + s);
            g.DrawLine(&pen, cx + s, cy - s, cx - s, cy + s);
        } else {
            g.DrawRectangle(&pen, cx - s * 0.85f, cy - s * 0.85f, s * 1.7f, s * 1.7f);
        }
    }
}

// ---- keyboard controls (the "Keyboard" row): the keys.ini lines of the controller's buttons, the same the quick menu's "Change keys" writes.
// One key per click; a key another button had moves to the clicked one and that button gets the clicked one's old keys (as in the quick
// menu). The names are those the game reads (SDL's), "key <n>" for a key without one (n: SDL's scancode, the USB number of the key).
struct KeyAction { const char *name; const wchar_t *en; const wchar_t *pt; const char *def; };
// Final Fantasy X; the defaults are keymap::defaults() of the game (host/keymap.cpp). The last two (God of War's) are never shown.
static const KeyAction kActions[] = {
    {"dpad_up", L"D-pad ↑  Move, menus", L"Direcional ↑  Mover, menus", "Up"},
    {"dpad_down", L"D-pad ↓  Move, menus", L"Direcional ↓  Mover, menus", "Down"},
    {"dpad_left", L"D-pad ←  Move, menus", L"Direcional ←  Mover, menus", "Left"},
    {"dpad_right", L"D-pad →  Move, menus", L"Direcional →  Mover, menus", "Right"},
    {"left_up", L"Left stick ↑  Move", L"Analógico esq. ↑  Mover", "W"},
    {"left_down", L"Left stick ↓  Move", L"Analógico esq. ↓  Mover", "S"},
    {"left_left", L"Left stick ←  Move", L"Analógico esq. ←  Mover", "A"},
    {"left_right", L"Left stick →  Move", L"Analógico esq. →  Mover", "D"},
    {"right_up", L"Right stick ↑  (not used)", L"Analógico dir. ↑  (não usado)", "none"},
    {"right_down", L"Right stick ↓  (not used)", L"Analógico dir. ↓  (não usado)", "none"},
    {"right_left", L"Right stick ←  (not used)", L"Analógico dir. ←  (não usado)", "none"},
    {"right_right", L"Right stick →  (not used)", L"Analógico dir. →  (não usado)", "none"},
    {"cross", L"✕ / A  Confirm, talk", L"✕ / A  Confirmar, falar", "Enter, Space, Keypad Enter"},
    {"circle", L"○ / B  Cancel, hold to walk", L"○ / B  Cancelar, manter p/ andar", "Backspace, Left Shift"},
    {"square", L"□ / X", L"□ / X", "F"},
    {"triangle", L"△ / Y  Menu, defend", L"△ / Y  Menu, defender", "Tab"},
    {"l1", L"L1 / LB  Switch character", L"L1 / LB  Trocar personagem", "Q"},
    {"r1", L"R1 / RB  Switch character", L"R1 / RB  Trocar personagem", "E"},
    {"l2", L"L2 / LT  Scroll back", L"L2 / LT  Página anterior", "Z"},
    {"r2", L"R2 / RT  Scroll forward", L"R2 / RT  Página seguinte", "C"},
    {"l3", L"L3 / LS  (L3+R3: quick menu)", L"L3 / LS  (L3+R3: menu rápido)", "none"},
    {"r3", L"R3 / RS  (L3+R3: quick menu)", L"R3 / RS  (L3+R3: menu rápido)", "none"},
    {"start", L"Start  Pause", L"Start  Pausa", "Esc, P"},
    {"select", L"Select / Back  Sphere Grid zoom", L"Select / Back  Zoom no Sphere Grid", "M"},
    {"roll", L"", L"", "none"},
    {"rage", L"", L"", "none"},
};
static const int kShownActions = 24, kAllActions = 26;
static int g_capture = -1;              // the controls row waiting for a key
static bool g_confirm_keys = false;     // "Restore the default keys" asks once
static std::wstring g_key_msg;          // what the last change did

// SDL's scancode (the USB number) of a key, from the PC scan code of a key message; 0 for a key that is not taken
static int sdl_scancode(LPARAM lp) {
    const int sc = (lp >> 16) & 0xFF;
    const bool ext = (lp >> 24) & 1;
    static const int k[0x59] = {
        0, 41, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 45, 46, 42, 43,      // 00 esc 1-0 - = backspace tab
        20, 26, 8, 21, 23, 28, 24, 12, 18, 19, 47, 48, 40, 224, 4, 22,      // 10 q-p [ ] enter lctrl a s
        7, 9, 10, 11, 13, 14, 15, 51, 52, 53, 225, 49, 29, 27, 6, 25,       // 20 d-l ; ' ` lshift \ z x c v
        5, 17, 16, 54, 55, 56, 229, 85, 226, 44, 57, 58, 59, 60, 61, 62,    // 30 b n m , . / rshift kp* lalt space caps f1-f5
        63, 64, 65, 66, 67, 83, 71, 95, 96, 97, 86, 92, 93, 94, 87, 89,     // 40 f6-f10 numlock scroll kp7-9 kp- kp4-6 kp+ kp1
        90, 91, 98, 99, 0, 0, 100, 68, 69};                                 // 50 kp2 kp3 kp0 kp. - - <> f11 f12
    if (sc >= 0x59) return 0;
    if (ext) switch (sc) {
        case 0x1C: return 88;   // keypad enter
        case 0x1D: return 228;  // right ctrl
        case 0x35: return 84;   // keypad /
        case 0x38: return 230;  // right alt
        case 0x47: return 74; case 0x48: return 82; case 0x49: return 75; case 0x4B: return 80; case 0x4D: return 79;
        case 0x4F: return 77; case 0x50: return 81; case 0x51: return 78; case 0x52: return 73; case 0x53: return 76;
        default: return 0;
    }
    return k[sc];
}
// the name the game reads for a scancode (SDL's key names), or "key <n>"
static std::string key_name(int sc) {
    if (sc >= 4 && sc <= 29) return std::string(1, static_cast<char>('A' + sc - 4));
    if (sc >= 30 && sc <= 38) return std::string(1, static_cast<char>('1' + sc - 30));
    if (sc >= 89 && sc <= 97) return "Keypad " + std::string(1, static_cast<char>('1' + sc - 89));
    switch (sc) {
    case 39: return "0"; case 40: return "Enter"; case 41: return "Esc"; case 42: return "Backspace"; case 43: return "Tab"; case 44: return "Space";
    case 45: return "Minus"; case 46: return "Plus"; case 51: return "Semicolon"; case 54: return "Comma"; case 55: return "Period";
    case 57: return "CapsLock"; case 61: return "F4"; case 63: return "F6"; case 64: return "F7"; case 67: return "F10"; case 69: return "F12";
    case 73: return "Insert"; case 74: return "Home"; case 75: return "PageUp"; case 76: return "Delete"; case 77: return "End"; case 78: return "PageDown";
    case 79: return "Right"; case 80: return "Left"; case 81: return "Down"; case 82: return "Up"; case 88: return "Keypad Enter"; case 98: return "Keypad 0";
    case 224: return "Left Ctrl"; case 225: return "Left Shift"; case 226: return "Left Alt"; case 228: return "Right Ctrl"; case 229: return "Right Shift"; case 230: return "Right Alt";
    default: return "key " + std::to_string(sc);
    }
}
// how a key is shown: its name, or the sign printed on it for "key <n>"
static std::string key_shown(const std::string &token) {
    if (token.rfind("key ", 0) != 0) return token;
    switch (std::atoi(token.c_str() + 4)) {
    case 47: return "["; case 48: return "]"; case 49: return "\\"; case 52: return "'"; case 53: return "`"; case 56: return "/"; case 100: return "<";
    case 84: return "Keypad /"; case 85: return "Keypad *"; case 86: return "Keypad -"; case 87: return "Keypad +"; case 99: return "Keypad .";
    default: return token;
    }
}
// what makes two ways of writing a key the same key: the scancode when the name is one of ours, else the squashed text
static std::string key_id(const std::string &token) {
    const std::string s = squash(token);
    if (s.rfind("key", 0) == 0 && s.size() > 3 && std::isdigit(static_cast<unsigned char>(s[3]))) return "sc" + s.substr(3);
    if (s == "return" || s == "enter") return "sc40";
    if (s == "escape" || s == "esc") return "sc41";
    for (int sc = 4; sc < 231; ++sc) {
        const std::string n = key_name(sc);
        if (n.rfind("key ", 0) != 0 && squash(n) == s) return "sc" + std::to_string(sc);
    }
    return s;
}
static std::vector<std::string> split_keys(const std::string &value) {
    std::vector<std::string> out;
    size_t from = 0;
    while (from <= value.size()) {
        size_t comma = value.find(',', from);
        if (comma == std::string::npos) comma = value.size();
        std::string t = value.substr(from, comma - from);
        while (!t.empty() && (t.back() == ' ' || t.back() == '\r' || t.back() == '\t')) t.pop_back();
        size_t a = 0;
        while (a < t.size() && (t[a] == ' ' || t[a] == '\t')) ++a;
        t = t.substr(a);
        if (!t.empty() && squash(t) != "none") out.push_back(t);
        from = comma + 1;
    }
    return out;
}
static std::vector<std::vector<std::string>> read_keys() {
    const std::string k = read_text(keys_path());
    std::vector<std::vector<std::string>> keys(kAllActions);
    for (int i = 0; i < kAllActions; ++i) {
        std::string raw;
        if (ini_get_raw(k, squash(kActions[i].name), raw)) {
            const size_t hash = raw.find(" #");
            keys[i] = split_keys(hash == std::string::npos ? raw : raw.substr(0, hash));
        } else keys[i] = split_keys(kActions[i].def);
    }
    return keys;
}
static void write_keys(const std::vector<std::vector<std::string>> &keys, const std::vector<int> &which) {
    std::string k = read_text(keys_path());
    for (int i : which) {
        std::string value;
        for (const std::string &t : keys[i]) value += (value.empty() ? "" : ", ") + t;
        const std::string name = kActions[i].name;
        k = ini_set(k, squash(name), name + std::string(name.size() < 12 ? 12 - name.size() : 1, ' ') + "= " + (value.empty() ? "none" : value));
    }
    make_dirs(saves_dir());
    write_text(keys_path(), k);
}
// (with the Japanese disc the circle confirms and the cross cancels: the game gives each line's keys to the other button, so Enter still confirms; host/window.cpp confirm_action)
static std::wstring label_of(int i) {
    if (ntsc_disc() && !std::strcmp(kActions[i].name, "cross")) return T(L"○ / B  Confirm, talk", L"○ / B  Confirmar, falar");
    if (ntsc_disc() && !std::strcmp(kActions[i].name, "circle")) return T(L"✕ / A  Cancel, hold to walk", L"✕ / A  Cancelar, manter p/ andar");
    return T(kActions[i].en, kActions[i].pt);
}
static std::wstring keys_shown(const std::vector<std::string> &keys) {
    std::string s;
    for (const std::string &t : keys) s += (s.empty() ? "" : ", ") + key_shown(t);
    return s.empty() ? T(L"none", L"nenhuma") : from_utf8(s);
}
// the key with scancode `sc` goes to action `a`
static void assign_key(int a, int sc) {
    if (sc == 58 || sc == 59 || sc == 60 || sc == 62 || sc == 65 || sc == 66 || sc == 68) {
        g_key_msg = T(L"F1, F2, F3, F5, F8, F9 and F11 belong to the game window (menu, picture, saves): choose another key.",
                      L"F1, F2, F3, F5, F8, F9 e F11 pertencem à janela do jogo (menu, imagem, saves): escolhe outra tecla.");
        return;
    }
    std::vector<std::vector<std::string>> keys = read_keys();
    const std::string name = key_name(sc), id = key_id(name);
    std::vector<std::string> moved;
    for (const std::string &t : keys[a]) if (key_id(t) != id) moved.push_back(t);
    keys[a] = {name};
    std::vector<int> changed{a};
    std::wstring others;
    for (int o = 0; o < kAllActions; ++o) {
        if (o == a) continue;
        auto &list = keys[o];
        const auto before = list.size();
        list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string &t) { return key_id(t) == id; }), list.end());
        if (list.size() == before) continue;
        if (o < kShownActions) {
            for (const std::string &m : moved)
                if (std::none_of(list.begin(), list.end(), [&](const std::string &t) { return key_id(t) == key_id(m); })) list.push_back(m);
            others += (others.empty() ? L"" : L"; ") + label_of(o) + L": " + keys_shown(list);
        }
        changed.push_back(o);
    }
    write_keys(keys, changed);
    g_key_msg = label_of(a) + L" = " + from_utf8(key_shown(name)) + (others.empty() ? L"" : T(L".   Swapped: ", L".   Trocado: ") + others);
}
static void restore_keys() {
    std::vector<std::vector<std::string>> keys(kAllActions);
    std::vector<int> all;
    for (int i = 0; i < kAllActions; ++i) { keys[i] = split_keys(kActions[i].def); all.push_back(i); }
    write_keys(keys, all);
    g_key_msg = T(L"The default keys are back.", L"As teclas predefinidas foram repostas.");
}

static void paint_controls(gp::Graphics &g, float px, float py, float pw, float H) {
    const std::vector<std::vector<std::string>> keys = read_keys();
    const float ph = H - py - static_cast<float>(S(96));
    fill_round(g, px, py, pw, ph, static_cast<float>(S(14)), kPanel);
    line_round(g, px, py, pw, ph, static_cast<float>(S(14)), kLine);
    text(g, T(L"Keyboard controls", L"Controlos do teclado"), px + static_cast<float>(S(24)), py + static_cast<float>(S(10)), pw / 2, static_cast<float>(S(30)),
         static_cast<float>(S(17)), kTitle);
    text(g, T(L"A controller works as it is: the names show its buttons.", L"Um comando funciona tal como está: os nomes mostram os seus botões."),
         px + pw / 2 - static_cast<float>(S(20)), py + static_cast<float>(S(10)), pw / 2, static_cast<float>(S(30)), static_cast<float>(S(12)), kDim,
         gp::FontStyleRegular, gp::StringAlignmentFar);
    const float top = py + static_cast<float>(S(46)), rowh = (ph - static_cast<float>(S(46)) - static_cast<float>(S(46))) / 12.0f;
    const float colw = (pw - static_cast<float>(S(24))) / 2;
    for (int i = 0; i < kShownActions; ++i) {
        const int col = i < 12 ? 0 : 1, row = i % 12;
        const float x = px + static_cast<float>(S(12)) + colw * static_cast<float>(col), y = top + rowh * static_cast<float>(row);
        const bool cap = g_capture == i, lit = cap || g_hover == 1000 + i;
        if (lit) fill_round(g, x, y + 1, colw - static_cast<float>(S(6)), rowh - 2, static_cast<float>(S(8)), kAccentSoft);
        text(g, label_of(i).c_str(), x + static_cast<float>(S(10)), y, colw * 0.6f, rowh, static_cast<float>(S(13)), lit ? kTitle : kText,
             gp::FontStyleRegular, gp::StringAlignmentNear, L"Segoe UI Symbol");
        const std::wstring k = cap ? T(L"Press a key  (Esc cancels)", L"Carrega numa tecla  (Esc cancela)") : keys_shown(keys[i]);
        text(g, k.c_str(), x + colw * 0.6f, y, colw * 0.4f - static_cast<float>(S(16)), rowh, static_cast<float>(S(13)), cap ? kAccent : lit ? kValue : kText,
             gp::FontStyleRegular, gp::StringAlignmentFar);
        g_hits.push_back({{static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x + colw - S(6)), static_cast<LONG>(y + rowh)}, 1000 + i});
    }
    const std::wstring note = g_key_msg.empty() ? T(L"Click a line, then press the key. F1 opens the game's menu; L3 + R3 on a controller.",
                                                    L"Clica numa linha e carrega na tecla. F1 abre o menu do jogo; L3 + R3 num comando.")
                                                : g_key_msg;
    text(g, note.c_str(), px + static_cast<float>(S(24)), py + ph - static_cast<float>(S(42)), pw - static_cast<float>(S(48)), static_cast<float>(S(34)),
         static_cast<float>(S(12)), g_key_msg.empty() ? kDim : kValue, gp::FontStyleRegular, gp::StringAlignmentNear, L"Segoe UI Symbol");
    // buttons: Restore the default keys (link), Back
    const float by = H - static_cast<float>(S(80)), bh = static_cast<float>(S(48)), bw = static_cast<float>(S(200));
    const float bx = px + pw - bw;
    fill_round(g, bx, by, bw, bh, static_cast<float>(S(12)), g_hover == 1100 ? rgba(255, 210, 110) : kAccent);
    text(g, T(L"Back", L"Voltar"), bx, by, bw, bh, static_cast<float>(S(17)), kDark, gp::FontStyleBold, gp::StringAlignmentCenter);
    g_hits.push_back({{static_cast<LONG>(bx), static_cast<LONG>(by), static_cast<LONG>(bx + bw), static_cast<LONG>(by + bh)}, 1100});
    text(g, g_confirm_keys ? T(L"Click again to restore the default keys", L"Clica outra vez para repor as teclas") : T(L"Restore the default keys", L"Repor as teclas predefinidas"),
         px + static_cast<float>(S(4)), by, static_cast<float>(S(320)), bh, static_cast<float>(S(14)), g_confirm_keys ? kDanger : g_hover == 1101 ? kAccent : kDim,
         gp::FontStyleUnderline);
    g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(by), static_cast<LONG>(px + S(300)), static_cast<LONG>(by + bh)}, 1101});
}

// A row with choices opens a list of all of them under its field (click, or Enter / space on the row); the keyboard's left and right still
// step through them. The disc image and HD texture rows list what can be done (choose a file or folder, go back to none).
static int g_open = -1;   // the row whose list is open
static int g_pick = 0;    // the choice lit in it (keyboard)
static bool lists(const Row &r) { return !r.toggle && !r.controls && !r.button(); }
static std::vector<std::wstring> choices(const Row &r, int &current) {
    std::vector<std::wstring> c;
    current = -1;
    if (r.steam == 3) {
        c.push_back(T(L"Choose a folder\u2026", L"Escolher pasta\u2026"));
        c.push_back(T(L"Found by itself", L"Encontrada sozinha"));
        if (steam_folder().empty()) current = 1;
    } else if (r.voices_iso) {
        c.push_back(T(L"Choose a file\u2026", L"Escolher ficheiro\u2026"));
        c.push_back(voices_copied() ? T(L"Delete the copy on this PC", L"Apagar a cópia deste PC") : T(L"None", L"Nenhum"));
    } else if (r.iso) {
        c.push_back(T(L"Choose a file\u2026", L"Escolher ficheiro\u2026"));
        if (!g_disc.empty()) c.push_back(T(L"The one in the game folder (games\\ffx)", L"A da pasta do jogo (games\\ffx)"));
        if (g_iso.empty() && !g_disc.empty()) current = 1;
    } else if (r.cheats) {
        for (int i = 0; i < kCheatCount; ++i) c.push_back(T(kCheats[i].en, kCheats[i].pt));
    } else if (r.folder) {
        c.push_back(T(L"Choose a folder\u2026", L"Escolher pasta\u2026"));
        c.push_back(T(L"Off", L"Desligadas"));
        if (g_textures.empty()) current = 1;
    } else {
        for (const wchar_t *v : r.values) c.push_back(v);
        current = r.value ? *r.value : look_index();
        if (r.preset) {   // the one with the resolution recommended for this card (or screen)
            const int rec = std::min(recommended_scale_index(), std::max(auto_scale(), 1));
            for (int k = 0; k < kPresetCustom; ++k)
                if (on_deck() ? k == kPresetDeck : k < kPresetDeck && kPresets[k].scale == std::max(rec, 1)) c[static_cast<size_t>(k)] += T(L"  \u00b7  recommended", L"  \u00b7  recomendada");
        }
    }
    return c;
}
// Three bars, as those of a phone's signal: how much an option asks of the graphics card (weight_of). Pale when the option is off
static void weight_bars(gp::Graphics &g, float x, float cy, int level, bool on) {
    const gp::Color c = level >= 3 ? kDanger : level == 2 ? kAccent : kGood;
    for (int i = 0; i < 3; ++i) {
        const float h = static_cast<float>(S(4 + 4 * i));
        fill_round(g, x + static_cast<float>(S(6 * i)), cy + static_cast<float>(S(6)) - h, static_cast<float>(S(4)), h, static_cast<float>(S(1)),
                   i >= level ? rgba(255, 255, 255, 26) : on ? c : gp::Color(80, c.GetR(), c.GetG(), c.GetB()));
    }
}
static void draw_chevron(gp::Graphics &g, float cx, float cy, float size, const gp::Color &c, bool down) {
    if (skip(cx - size, cy - size, 2 * size, 2 * size)) return;
    gp::Pen pen(c, std::max(1.5f, size / 4.5f));
    pen.SetStartCap(gp::LineCapRound);
    pen.SetEndCap(gp::LineCapRound);
    pen.SetLineJoin(gp::LineJoinRound);
    const float h = size / 2;
    gp::PointF pts[3];
    if (down) { pts[0] = {cx - h, cy - h / 2}; pts[1] = {cx, cy + h / 2}; pts[2] = {cx + h, cy - h / 2}; }
    else { pts[0] = {cx - h / 2, cy - h}; pts[1] = {cx + h / 2, cy}; pts[2] = {cx - h / 2, cy + h}; }
    g.DrawLines(&pen, pts, 3);
}

// ---- the version, and a look for a newer one on GitHub (VODKA's launcher: "Check for updates", for those who play an old version).
// Once a day by itself when the launcher opens, or on a click; only the release's name is read (api.github.com, WinHTTP), nothing is sent
// but the request. FFX_UPDATE_TEST=<tag> (tests) answers with that tag without the network.
static const wchar_t *const kRepo = L"Squall1904/ffx-recomp";
enum UpdateState { kUpIdle, kUpChecking, kUpLatest, kUpNewer, kUpFailed };
static UpdateState g_update = kUpIdle;
static std::wstring g_update_tag;   // the newest release's name ("v1.1.0")
static std::wstring version_text() {
    static std::wstring v;
    if (v.empty()) {
        std::string t = read_text(g_dir + L"\\VERSION");
        while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
        v = t.empty() ? L"?" : from_utf8(t);
    }
    return v;
}
static std::vector<int> version_numbers(const std::wstring &t) {
    std::vector<int> n;
    int cur = -1;
    for (wchar_t c : t) {
        if (c >= L'0' && c <= L'9') cur = (cur < 0 ? 0 : cur * 10) + (c - L'0');
        else if (cur >= 0) n.push_back(cur), cur = -1;
    }
    if (cur >= 0) n.push_back(cur);
    return n;
}
static void update_answer(const std::wstring &tag) {   // newer than this one, or not
    g_update_tag = tag;
    g_update = version_numbers(tag) > version_numbers(version_text()) ? kUpNewer : kUpLatest;
}
static long long today() { return static_cast<long long>(std::time(nullptr) / 86400); }
// What GitHub says about the latest release, read over HTTPS into memory: no file is downloaded. Empty when there is no answer
static std::string latest_release() {
    std::string out;
    const HINTERNET net = WinHttpOpen(L"FFX Recomp", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!net) return out;
    WinHttpSetTimeouts(net, 10000, 10000, 15000, 15000);
    if (const HINTERNET host = WinHttpConnect(net, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0)) {
        if (const HINTERNET ask = WinHttpOpenRequest(host, L"GET", (std::wstring(L"/repos/") + kRepo + L"/releases/latest").c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH)) {
            DWORD code = 0, size = sizeof code;
            if (WinHttpSendRequest(ask, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(ask, nullptr) &&
                WinHttpQueryHeaders(ask, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &size, nullptr) && code == 200) {
                char part[4096];
                DWORD got = 0;
                while (out.size() < 262144 && WinHttpReadData(ask, part, sizeof part, &got) && got) out.append(part, got);
            }
            WinHttpCloseHandle(ask);
        }
        WinHttpCloseHandle(host);
    }
    WinHttpCloseHandle(net);
    return out;
}
static void check_updates() {
    if (g_update == kUpChecking) return;
    wchar_t test[64];
    if (GetEnvironmentVariableW(L"FFX_UPDATE_TEST", test, 64)) { update_answer(test); InvalidateRect(g_win, nullptr, FALSE); return; }
    g_update = kUpChecking;
    InvalidateRect(g_win, nullptr, FALSE);
    std::thread([] {
        std::wstring tag;
        const std::string j = latest_release();
        const size_t k = j.find("\"tag_name\"");
        const size_t colon = k == std::string::npos ? k : j.find(':', k);
        const size_t q1 = colon == std::string::npos ? colon : j.find('"', colon);
        const size_t q2 = q1 == std::string::npos ? q1 : j.find('"', q1 + 1);
        if (q2 != std::string::npos && q2 > q1 + 1 && q2 - q1 < 40) tag = from_utf8(j.substr(q1 + 1, q2 - q1 - 1));
        PostMessageW(g_win, WM_APP + 7, 0, reinterpret_cast<LPARAM>(new std::wstring(tag)));
    }).detach();
}
static void update_at_start() {   // the answer of the last look; a new look once a day
    const std::string l = read_text(launcher_ini());
    std::string day, tag;
    if (ini_get_raw(l, "update_latest", tag) && !tag.empty()) update_answer(from_utf8(tag));
    if (g_set.update_check && (!ini_get_raw(l, "update_day", day) || std::atoll(day.c_str()) != today())) check_updates();
}

#include "compare.inc"   // the comparison pictures of the Picture tab, under what the option does

#ifdef FFX_PAL
static void text_fit(gp::Graphics &g, const wchar_t *s, float x, float y, float w, float h, float size, const gp::Color &c, int style = gp::FontStyleRegular) {   // a little smaller when it is too long
    while (size > static_cast<float>(S(10)) && text_width(g, s, size, style) > w) size -= 0.5f;
    text(g, s, x, y, w + static_cast<float>(S(6)), h, size, c, style);
}
// Under the rows of Discs: at the left the discs that give the texts, one for each language, with their numbers; at the right the voices, and what the choice in use needs (the user's request, 27/12: which
// number each one is, said plainly). What is in use is lit; a tick beside each disc that is here.
static void discs_table(gp::Graphics &g, float px, float y, float pw, float end) {
    if (end - y < static_cast<float>(S(150))) return;
    fill_round(g, px, y, pw, end - y, static_cast<float>(S(14)), kPanel);
    line_round(g, px, y, pw, end - y, static_cast<float>(S(14)), kLine);
    const int d = disc_now();
    const bool ja = g_set.voices != 0;
    const float s8 = static_cast<float>(S(8)), h = static_cast<float>(S(20)), size = static_cast<float>(S(13)), small = static_cast<float>(S(12)), top = y + static_cast<float>(S(10)), first = top + static_cast<float>(S(25));
    const float lx = px + static_cast<float>(S(26)), lw = pw / 2 - static_cast<float>(S(44)), rx = px + pw / 2 + static_cast<float>(S(14)), rw = pw / 2 - static_cast<float>(S(34));
    const auto line = [&](float x, float w, float at, const wchar_t *what, const wchar_t *number, bool lit, bool here) {
        if (lit) fill_round(g, x - s8, at, w + 2 * s8, h, static_cast<float>(S(6)), kAccentSoft);
        text_fit(g, what, x, at, w - static_cast<float>(S(number ? 96 : 0)), h, size, lit ? kValue : kText);
        if (number) text(g, number, x, at, w - static_cast<float>(S(20)), h, size, lit ? kValue : kDim, gp::FontStyleRegular, gp::StringAlignmentFar);
        if (here) text(g, L"\u2713", x, at, w, h, size, kAccent, gp::FontStyleBold, gp::StringAlignmentFar);
    };
    text(g, T(L"Texts: one of these discs", L"Textos: um destes discos"), lx, top, lw, h, static_cast<float>(S(14)), kTitle, gp::FontStyleBold);
    const wchar_t *const names[] = {T(L"English", L"Inglês"), T(L"French", L"Francês"), T(L"German", L"Alemão"), T(L"Italian", L"Italiano"), T(L"Spanish", L"Espanhol"), T(L"Japanese (International)", L"Japonês (International)")};
    for (int k = 0; k <= kInternational; ++k) line(lx, lw, first + h * static_cast<float>(k), names[k], kSerials[k], k == d, k == d || have_kind(k));
    text(g, T(L"Voices", L"Vozes"), rx, top, rw, h, static_cast<float>(S(14)), kTitle, gp::FontStyleBold);
    line(rx, rw, first, T(L"English", L"Inglês"), nullptr, !ja, false);
    text_fit(g, T(L"On every one of those discs", L"Já vêm em todos esses discos"), rx + static_cast<float>(S(84)), first, rw - static_cast<float>(S(84)), h, small, kDim);
    line(rx, rw, first + h, T(L"Japanese", L"Japonês"), kSerials[kFirstJapanese], ja, !voices_source().empty());
    float at = first + 2 * h + static_cast<float>(S(3));
    at += wrap_text(g, (std::wstring(T(L"Add the first Japanese disc, from 2001", L"Junta o primeiro disco japonês, de 2001")) + (g_lang == 6 ? L"。" : L". ") + T(L"It is needed only once: copy its voices to this PC, and it can be put away.", L"Só é preciso uma vez: copias as vozes para este PC e depois podes guardar o disco.")).c_str(), rx, at, rw, small, kDim);
    if (d >= 0)   // ("Your choice needs: SCES-50490 + SLPS-25050")
        text_fit(g, (std::wstring(T(L"Your choice needs: ", L"A tua escolha precisa de: ")) + kSerials[d] + (ja ? std::wstring(L" + ") + kSerials[kFirstJapanese] : std::wstring())).c_str(), rx, first + 5 * h, rw, h, size, kAccent, gp::FontStyleBold);
}
#endif
static void paint(HDC dc, const std::vector<RECT> &parts = {}) {   // parts: what has to be drawn again (none: all of it)
    RECT rc;
    GetClientRect(g_win, &rc);
    const int W = rc.right, H = rc.bottom;
    const Drawing drawing;   // (the rows and the files are asked for many times in one drawing: once is enough)
    if (g_sky.fit(dc, W, H)) {   // the background: made once
        gp::Graphics g(g_sky.dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        gp::LinearGradientBrush bg(gp::Point(0, 0), gp::Point(0, H), kBgTop, kBgBottom);
        g.FillRectangle(&bg, 0, 0, W, H);
        // a soft glow behind the title
        {
            gp::GraphicsPath glow;
            glow.AddEllipse(static_cast<float>(W) * 0.15f, -static_cast<float>(S(120)), static_cast<float>(W) * 0.7f, static_cast<float>(S(260)));
            gp::PathGradientBrush pb(&glow);
            pb.SetCenterColor(rgba(242, 193, 78, 40));
            gp::Color edge = rgba(242, 193, 78, 0);
            int n = 1;
            pb.SetSurroundColors(&edge, &n);
            g.FillPath(&pb, &glow);
        }
    }
    g_parts = g_back.fit(dc, W, H) ? std::vector<RECT>() : parts;
    const std::vector<RECT> drawn = g_parts.empty() ? std::vector<RECT>{rc} : g_parts;
    const HDC mem = g_back.dc;
    for (const RECT &r : drawn) BitBlt(mem, r.left, r.top, r.right - r.left, r.bottom - r.top, g_sky.dc, r.left, r.top, SRCCOPY);
    {
        gp::Graphics g(mem);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(gp::TextRenderingHintAntiAliasGridFit);
        for (size_t i = 0; i < g_parts.size(); ++i) {
            const RECT &r = g_parts[i];
            g.SetClip(gp::Rect(r.left, r.top, r.right - r.left, r.bottom - r.top), i ? gp::CombineModeUnion : gp::CombineModeReplace);
        }
        g_hits.clear();
        const float m = static_cast<float>(S(34));
        text(g, L"FINAL FANTASY X", m, static_cast<float>(S(26)), static_cast<float>(W) - 2 * m, static_cast<float>(S(44)), static_cast<float>(S(34)), kTitle,
             gp::FontStyleRegular, gp::StringAlignmentNear, L"Segoe UI Light");
        text(g, L"RECOMP", m + static_cast<float>(S(300)), static_cast<float>(S(34)), static_cast<float>(S(120)), static_cast<float>(S(30)), static_cast<float>(S(13)), kAccent,
             gp::FontStyleBold);
        {   // the version and the look for a newer one, after RECOMP
            const float vx = m + static_cast<float>(S(372)), vy = static_cast<float>(S(34)), vh = static_cast<float>(S(30));
            text(g, (L"v" + version_text()).c_str(), vx, vy, static_cast<float>(S(60)), vh, static_cast<float>(S(12)), kDim);
            // the last answer (a newer version is a link to its page), then a box that looks again at once (the user, 21/12: "a box
            // next to Up to date"; the Advanced setting went)
            const float ux = vx + static_cast<float>(S(56)), fs = static_cast<float>(S(12));
            std::wstring t;
            gp::Color c = kDim;
            int style = gp::FontStyleRegular, id = 0;
            switch (g_update) {
            case kUpChecking: t = T(L"Checking\u2026", L"A procurar\u2026"); break;
            case kUpLatest: t = T(L"Up to date", L"Est\u00e1s na mais recente"); break;
            case kUpNewer: t = T(L"New version: ", L"Vers\u00e3o nova: ") + g_update_tag + L" \u203a"; c = g_hover == 909 ? kValue : kAccent; style = gp::FontStyleBold; id = 909; break;
            case kUpFailed: t = T(L"No answer from GitHub", L"Sem resposta do GitHub"); break;
            default: break;
            }
            float tw = 0;
            if (!t.empty()) {
                const gp::Font &font = font_of(face_of(t.c_str()), fs, style);
                gp::RectF out;
                g.MeasureString(t.c_str(), -1, &font, gp::PointF(0, 0), &out);
                tw = out.Width;
                text(g, t.c_str(), ux, vy, tw + static_cast<float>(S(4)), vh, fs, c, style);
                if (id) g_hits.push_back({{static_cast<LONG>(ux), static_cast<LONG>(vy), static_cast<LONG>(ux + tw), static_cast<LONG>(vy + vh)}, id});
            }
            const std::wstring b = T(L"Check for updates", L"Procurar atualiza\u00e7\u00f5es");
            const gp::Font &font = font_of(face_of(b.c_str()), fs, gp::FontStyleRegular);
            gp::RectF out;
            g.MeasureString(b.c_str(), -1, &font, gp::PointF(0, 0), &out);
            const float bh = static_cast<float>(S(24)), bw = out.Width + static_cast<float>(S(18));
            const float bx = ux + (tw > 0 ? tw + static_cast<float>(S(10)) : 0.0f), by = vy + (vh - bh) / 2;
            const bool busy = g_update == kUpChecking, hot = g_hover == 908 && !busy;
            fill_round(g, bx, by, bw, bh, static_cast<float>(S(6)), hot ? rgba(255, 255, 255, 22) : rgba(255, 255, 255, 10));
            line_round(g, bx, by, bw, bh, static_cast<float>(S(6)), hot ? rgba(242, 193, 78, 150) : kLine);
            text(g, b.c_str(), bx, by, bw, bh, fs, busy ? kDim : (hot ? kValue : kText), gp::FontStyleRegular, gp::StringAlignmentCenter);
            if (!busy) g_hits.push_back({{static_cast<LONG>(bx), static_cast<LONG>(by), static_cast<LONG>(bx + bw), static_cast<LONG>(by + bh)}, 908});
        }
        {   // the language: a field with the flag and the name; a click opens the list (lang_list_paint, over everything)
            const float lw = static_cast<float>(S(170)), lh = static_cast<float>(S(32)), lx = static_cast<float>(W) - m - lw, ly = static_cast<float>(S(28));
            const bool hot = g_hover == 904 || g_lang_open;
            fill_round(g, lx, ly, lw, lh, static_cast<float>(S(8)), hot ? rgba(255, 255, 255, 22) : rgba(255, 255, 255, 12));
            line_round(g, lx, ly, lw, lh, static_cast<float>(S(8)), hot ? rgba(242, 193, 78, 150) : kLine);
            const float fw = static_cast<float>(S(27)), fh = static_cast<float>(S(18));
            draw_flag(g, g_lang, lx + static_cast<float>(S(10)), ly + (lh - fh) / 2, fw, fh, true, false);
            text(g, lang_name(g_lang), lx + static_cast<float>(S(46)), ly, lw - static_cast<float>(S(72)), lh, static_cast<float>(S(14)), hot ? kValue : kText);
            draw_chevron(g, lx + lw - static_cast<float>(S(16)), ly + lh / 2, static_cast<float>(S(9)), hot ? kAccent : kDim, true);
            g_hits.push_back({{static_cast<LONG>(lx), static_cast<LONG>(ly), static_cast<LONG>(lx + lw), static_cast<LONG>(ly + lh)}, 904});
        }
        text(g, edition(), m, static_cast<float>(S(68)), static_cast<float>(W) - 2 * m, static_cast<float>(S(22)), static_cast<float>(S(13)), kDim);
        // author signature (framework.md 4: every recomp launcher, subtle, in a corner)
        text(g, L"by Squall1904", static_cast<float>(S(12)), static_cast<float>(H) - static_cast<float>(S(26)), static_cast<float>(S(200)),
             static_cast<float>(S(22)), static_cast<float>(S(12)), rgba(242, 193, 78, 210), gp::FontStyleRegular, gp::StringAlignmentNear);

        const float px = m, py = static_cast<float>(S(106)), pw = static_cast<float>(W) - 2 * m;
        const float rowh = static_cast<float>(S(static_cast<float>(row_height()))), rowf = std::min(static_cast<float>(S(32)), rowh - static_cast<float>(S(4)));   // a row, and the field in it
        if (g_mode == kSettings) {
            // the settings on the left, the sidebar on the right (what the setting in focus does and costs, the video memory)
            const float pw_all = pw, side_gap = static_cast<float>(S(16)), side_w = static_cast<float>(S(kSideW));
            const float pw = pw_all - side_gap - side_w;
            {   // the tabs
                const float gap = static_cast<float>(S(8)), th = static_cast<float>(S(36));
                float need[kTabCount], all = 0, next = px;   // each as wide as its name asks, with the same room around it (seven names do not fit in seven equal parts: French)
                for (int at = 0; at < kTabCount; ++at) all += need[at] = text_width(g, tab_name(kTabOrder[at]), static_cast<float>(S(15)), gp::FontStyleBold);
                for (int at = 0; at < kTabCount; ++at) {
                    const int t = kTabOrder[at];
                    const float tx = next, tw = std::floor(need[at] + (pw - gap * (kTabCount - 1) - all) / kTabCount);
                    next += tw + gap;
                    const bool on = t == g_tab, hot = g_hover == 1200 + t;
                    fill_round(g, tx, py, tw, th, static_cast<float>(S(10)), on ? kAccent : hot ? rgba(255, 255, 255, 26) : rgba(255, 255, 255, 12));
                    if (!on) line_round(g, tx, py, tw, th, static_cast<float>(S(10)), hot ? rgba(242, 193, 78, 150) : kLine);
                    text(g, tab_name(t), tx, py, tw, th, static_cast<float>(S(15)), on ? kDark : hot ? kTitle : kText, on ? gp::FontStyleBold : gp::FontStyleRegular,
                         gp::StringAlignmentCenter);
                    g_hits.push_back({{static_cast<LONG>(tx), static_cast<LONG>(py), static_cast<LONG>(tx + tw), static_cast<LONG>(py + th)}, 1200 + t});
                }
            }
            const float py = static_cast<float>(S(106 + kTabsH));   // the rows, under the tabs
            const std::vector<Row> r = rows();
            const float ph = rowh * static_cast<float>(r.size()) + static_cast<float>(S(16));
            fill_round(g, px, py, pw, ph, static_cast<float>(S(14)), kPanel);
            line_round(g, px, py, pw, ph, static_cast<float>(S(14)), kLine);
            for (size_t i = 0; i < r.size(); ++i) {
                const float y = py + static_cast<float>(S(8)) + rowh * static_cast<float>(i);
                const int id = 100 + static_cast<int>(i) * 4;
                const bool lit = g_hover / 4 == id / 4 || g_focus == static_cast<int>(i);
                if (lit) fill_round(g, px + static_cast<float>(S(8)), y + 2, pw - static_cast<float>(S(16)), rowh - 4, static_cast<float>(S(9)), kAccentSoft);
                if (row_changed(r[i])) {   // not the default
                    gp::SolidBrush dot(kAccent);
                    const float d = static_cast<float>(S(6));
                    g.FillEllipse(&dot, px + static_cast<float>(S(13)), y + rowh / 2 - d / 2, d, d);
                }
                const wchar_t *under = r[i].toggle && r[i].toggle == &g_set.film_skip ? T(L"Tutorials can always be skipped, regardless of this option", L"Podes sempre saltar os tutoriais, com ou sem esta opção") : nullptr;   // (the user's request, 25/12)
                if (r[i].scenery)
                    under = !g_set.hd ? T(L"Only used with HD scenery on", L"Só servem com os Cenários em HD ligados")
                            : scenery_all_made() ? nullptr : T(L"Backgrounds only. For slower cards: a fast one makes them as you play", L"Só os fundos. Para placas mais lentas: uma rápida fá-los enquanto jogas");
                if (r[i].films)
                    under = !g_set.film_hd ? T(L"Only used with HD films on", L"S\u00f3 servem com os Filmes em HD ligados")
                            : films_all_made() ? nullptr : T(L"Made once, they play in HD with almost no work for the card", L"Feitos uma vez, passam em HD quase sem trabalho para a placa");
#ifdef FFX_PAL
                if (r[i].value == &g_set.voices && g_set.voices && voices_source().empty()) under = T(L"Its disc is missing: choose it below", L"Falta o disco: escolhe-o em baixo");
                if (r[i].toggle == &g_set.bonus_en) under = g_set.voices ? T(L"The Dark Aeons only speak English; off, there are only subtitles", L"Os Dark Aeons só falam inglês; desligado, ficam só as legendas") : T(L"Only with the Japanese voices on", L"Só com as vozes japonesas ligadas");
                if (r[i].copy && !voices_whole()) under = voices_copied() ? T(L"Your copy has no films yet: copy once more, with their disc", L"A tua cópia ainda não tem os filmes: copia outra vez, com o disco delas") : T(L"About 1.1 GB. After that, their disc is not needed any more", L"Cerca de 1,1 GB. Depois disso, o disco delas já não é preciso");
                if (r[i].iso && disc_now() >= 0) under = kDiscNames[disc_now()];
                if (r[i].voices_iso) under = kDiscNames[kFirstJapanese];
#endif
                if (r[i].toggle == &g_set.mods) under = mods_under();
                if (r[i].toggle == &g_set.no_battles) under = T(L"R3 (right stick) turns it on and off while you play", L"O R3 (analógico direito) liga e desliga durante o jogo");   // (the user's request, 27/12)
                if (r[i].mod) under = mod_under(g_mods[static_cast<size_t>(r[i].mod - 1)]);
                if (r[i].rate && g_set.rate == 2) under = T(L"Dialogues can get out of sync", L"Os diálogos podem ficar dessincronizados");   // (the user's request, 25/12)
#ifdef FFX_PAL
                const bool waits = (r[i].mod && !g_set.mods) || (r[i].toggle == &g_set.bonus_en && !g_set.voices);   // (it does nothing until another option is on)
#else
                const bool waits = r[i].mod && !g_set.mods;
#endif
                text(g, r[i].label, px + static_cast<float>(S(26)), under ? y - static_cast<float>(S(8)) : y, static_cast<float>(S(r[i].button() || r[i].mod || r[i].toggle == &g_set.bonus_en ? 440 : 260)), rowh, static_cast<float>(S(16)), waits ? kDim : lit ? kTitle : kText);
                if (under) text(g, under, px + static_cast<float>(S(26)), y + static_cast<float>(S(rowh < static_cast<float>(S(37)) ? 9 : 11)), static_cast<float>(S(r[i].button() || r[i].toggle ? 440 : r[i].iso || r[i].voices_iso ? 325 : 260)), rowh, static_cast<float>(S(12)), r[i].rate ? kDanger : kDim);
                const float right = px + pw - static_cast<float>(S(24));
                if (has_weight(r[i])) {
                    const int now = r[i].value ? *r[i].value : r[i].folder ? 0 : 1;
                    const int w = weight_of(r[i], now);
                    weight_bars(g, right - static_cast<float>(S(290 + 34)), y + rowh / 2, w, r[i].toggle ? *r[i].toggle : !r[i].folder || !g_textures.empty());
                }
                if (r[i].toggle) {
                    const bool on = *r[i].toggle;
                    const float tw = static_cast<float>(S(46)), th = static_cast<float>(S(24));
                    const float tx = right - tw, ty = y + (rowh - th) / 2;
                    fill_round(g, tx, ty, tw, th, th / 2, on ? waits ? rgba(242, 193, 78, 90) : kAccent : waits ? rgba(78, 84, 100, 110) : rgba(78, 84, 100));   // (a mod that is on while Mods is off waits)
                    gp::SolidBrush knob(waits && !r[i].mod ? kDim : rgba(250, 250, 252));
                    const float d = th - static_cast<float>(S(6));
                    g.FillEllipse(&knob, on ? tx + tw - d - static_cast<float>(S(3)) : tx + static_cast<float>(S(3)), ty + static_cast<float>(S(3)), d, d);
                    g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(y), static_cast<LONG>(px + pw), static_cast<LONG>(y + rowh)}, id + 2});
                } else if (r[i].button()) {   // something to do, not a setting: a button that asks first; only a word when there is nothing left to do (the user's report, 25/12)
                    if (r[i].mods_folder || r[i].steam ? false : r[i].copy ? voices_whole() : r[i].films ? films_all_made() : scenery_all_made())
                        text(g, r[i].values[0], right - static_cast<float>(S(290)), y, static_cast<float>(S(290)), rowh, static_cast<float>(S(14)), kDim, gp::FontStyleRegular, gp::StringAlignmentFar);
                    else {
                        const float bw = static_cast<float>(S(120)), bh = static_cast<float>(S(30)), bx = right - bw, by = y + (rowh - bh) / 2;
                        fill_round(g, bx, by, bw, bh, bh / 2, lit ? kAccent : rgba(242, 193, 78, 26));
                        line_round(g, bx, by, bw, bh, bh / 2, kAccent);
                        text(g, r[i].values[0], bx, by, bw, bh, static_cast<float>(S(14)), lit ? kDark : kValue, gp::FontStyleBold, gp::StringAlignmentCenter);
                    }
                    g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(y), static_cast<LONG>(px + pw), static_cast<LONG>(y + rowh)}, id + 2});
                } else {
                    // the value in a field with a chevron: down (a list opens) or right (another page)
                    const int value = r[i].folder || r[i].cheats ? 0 : r[i].value ? *r[i].value : look_index();
                    const float fw = static_cast<float>(S(290)), fh = rowf;
                    const float fx = right - fw, fy = y + (rowh - fh) / 2;
                    const bool open = g_open == static_cast<int>(i);
                    fill_round(g, fx, fy, fw, fh, static_cast<float>(S(8)), open ? rgba(255, 255, 255, 30) : lit ? rgba(255, 255, 255, 22) : rgba(255, 255, 255, 12));
                    line_round(g, fx, fy, fw, fh, static_cast<float>(S(8)), open || lit ? rgba(242, 193, 78, 150) : kLine);
                    text(g, r[i].values[static_cast<size_t>(value)], fx + static_cast<float>(S(12)), y, fw - static_cast<float>(S(44)), rowh, static_cast<float>(S(15)),
                         lit || open ? kValue : kText, gp::FontStyleRegular, gp::StringAlignmentNear);
#ifdef FFX_PAL
                    if (r[i].texts || (r[i].value == &g_set.voices && g_set.voices))   // the number of the disc it comes from
                        text(g, kSerials[r[i].texts ? std::min(value, kInternational) : kFirstJapanese], fx, y, fw - static_cast<float>(S(34)), rowh, static_cast<float>(S(12)), kDim, gp::FontStyleRegular, gp::StringAlignmentFar);
#endif
                    draw_chevron(g, fx + fw - static_cast<float>(S(18)), y + rowh / 2, static_cast<float>(S(10)), lit || open ? kAccent : kDim, !r[i].controls);
                    if (r[i].value == &g_set.icons && value > 0) pad_glyphs(g, fx + fw - static_cast<float>(S(34)), y + rowh / 2, static_cast<float>(S(20)), value - 1);
                    g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(y), static_cast<LONG>(px + pw), static_cast<LONG>(y + rowh)}, id + 2});
                }
            }
#ifdef FFX_PAL
            if (g_tab == 6) discs_table(g, px, py + ph + static_cast<float>(S(10)), pw, py + static_cast<float>(S(static_cast<float>(kBodyH))) + static_cast<float>(S(16)));
#endif
            {   // the sidebar: the VRAM box, then the setting in focus (under the mouse, or the keyboard's)
                const int lit = g_hover >= 100 && g_hover < 900 ? (g_hover - 100) / 4 : g_focus;
                const Row *const shown = lit >= 0 && lit < static_cast<int>(r.size()) ? &r[static_cast<size_t>(lit)] : nullptr;
                info_for(shown);
                const float sx = px + pw + side_gap, sy = static_cast<float>(S(106)), pad = static_cast<float>(S(16)), cw = side_w - 2 * pad;
                // as tall as the longest tab, on every tab: it does not change its size from one to the next, and no text is cut
                const float sh = std::max(py + ph - sy, py + static_cast<float>(S(static_cast<float>(kBodyH))) + static_cast<float>(S(16)) - sy);
                const float ah = static_cast<float>(S(122));
                fill_round(g, sx, sy, side_w, ah, static_cast<float>(S(14)), kPanel);
                line_round(g, sx, sy, side_w, ah, static_cast<float>(S(14)), kLine);
                const double part = g_side.vram_total > 0 ? static_cast<double>(g_side.vram_need) / static_cast<double>(g_side.vram_total) : -1;
                const bool full = part > 0.9;
                text(g, L"VRAM", sx + pad, sy + static_cast<float>(S(10)), cw / 2, static_cast<float>(S(24)), static_cast<float>(S(15)), kTitle, gp::FontStyleBold);
                const std::wstring v = L"~" + gb(g_side.vram_need) + (g_side.vram_total > 0 ? std::wstring(T(L" of ", L" de ")) + gb(g_side.vram_total) : L"");
                text(g, v.c_str(), sx + pad + cw / 3, sy + static_cast<float>(S(10)), cw * 2 / 3, static_cast<float>(S(24)), static_cast<float>(S(14)), full ? kDanger : kValue,
                     gp::FontStyleRegular, gp::StringAlignmentFar);
                const float bh2 = static_cast<float>(S(6)), by2 = sy + static_cast<float>(S(40));
                fill_round(g, sx + pad, by2, cw, bh2, bh2 / 2, rgba(255, 255, 255, 30));
                if (part >= 0) fill_round(g, sx + pad, by2, std::max(bh2, cw * static_cast<float>(std::min(1.0, part))), bh2, bh2 / 2, full ? kDanger : kAccent);
                std::wstring how = T(L"Space: what everything on takes up", L"Espaço: quanto ocupa tudo o que ligaste");
                if (full) how = T(L"Too little memory: lower the resolution", L"Pouca memória: baixa a resolução");
                text(g, how.c_str(), sx + pad, sy + static_cast<float>(S(50)), cw, static_cast<float>(S(22)), static_cast<float>(S(12)), full ? kDanger : kDim);
                {   // the second half: what the bars beside the options say, under a title of its own. VRAM is space and the bars are effort: under one title they read as the same thing (the user, 25/12)
                    const float ly = sy + static_cast<float>(S(76));
                    fill_round(g, sx + pad, ly - static_cast<float>(S(4)), cw, std::max(1.0f, static_cast<float>(S(1))), 0.5f, kLine);
                    gp::RectF out;
                    const wchar_t *title = T(L"Effort", L"Esforço");
                    const gp::Font &bold = font_of(face_of(title), static_cast<float>(S(15)), gp::FontStyleBold);
                    const gp::Font &font = font_of(face_of(title), static_cast<float>(S(12)), gp::FontStyleRegular);
                    g.MeasureString(title, -1, &bold, gp::PointF(0, 0), &out);
                    const float head = out.Width;
                    text(g, title, sx + pad, ly, head + static_cast<float>(S(4)), static_cast<float>(S(24)), static_cast<float>(S(15)), kTitle, gp::FontStyleBold);
                    float wide[3], all = 0;
                    for (int w = 0; w < 3; ++w) {
                        g.MeasureString(cost_word(w + 1), -1, &font, gp::PointF(0, 0), &out);
                        wide[w] = out.Width, all += static_cast<float>(S(21)) + out.Width;
                    }
                    const float gap = std::clamp((cw - head - static_cast<float>(S(6)) - all) / 2, 0.0f, static_cast<float>(S(10)));
                    float x = sx + pad + cw - all - 2 * gap;   // against the right edge, as the numbers above
                    for (int w = 0; w < 3; ++w) {
                        weight_bars(g, x, ly + static_cast<float>(S(12)), w + 1, true);
                        text(g, cost_word(w + 1), x + static_cast<float>(S(20)), ly + static_cast<float>(S(1)), wide[w] + static_cast<float>(S(4)), static_cast<float>(S(22)), static_cast<float>(S(12)), kText);
                        x += static_cast<float>(S(21)) + wide[w] + gap;
                    }
                    text(g, T(L"How hard your graphics card has to work", L"Quanto a tua placa tem de trabalhar"), sx + pad, sy + static_cast<float>(S(96)), cw,
                         static_cast<float>(S(22)), static_cast<float>(S(12)), kDim);
                }
                const float dy = sy + ah + static_cast<float>(S(12)), dh = sh - ah - static_cast<float>(S(12));
                fill_round(g, sx, dy, side_w, dh, static_cast<float>(S(14)), kPanel);
                line_round(g, sx, dy, side_w, dh, static_cast<float>(S(14)), kLine);
                g_box = {static_cast<LONG>(sx) - 2, static_cast<LONG>(dy) - 2, static_cast<LONG>(sx + side_w) + 3, static_cast<LONG>(dy + dh) + 3};
                const gp::GraphicsState was = g.Save();
                g.SetClip(gp::RectF(sx, dy, side_w, dh), gp::CombineModeIntersect);
                float y = dy + static_cast<float>(S(14));
                if (!g_side.title.empty()) {
                    y += wrap_text(g, g_side.title.c_str(), sx + pad, y, cw, static_cast<float>(S(17)), kTitle, gp::FontStyleBold) + static_cast<float>(S(8));
                    for (std::size_t from = 0; from < g_side.text.size();) {   // (half a line between two paragraphs)
                        const std::size_t to = std::min(g_side.text.find(L"\n\n", from), g_side.text.size());
                        y += wrap_text(g, g_side.text.substr(from, to - from).c_str(), sx + pad, y, cw, static_cast<float>(S(13)), kText) + static_cast<float>(S(to < g_side.text.size() ? 7 : 12));
                        from = to + 2;
                    }
                    for (const auto &f : g_side.facts) {
                        if (y + static_cast<float>(S(20)) > dy + dh) break;   // (a line that does not fit whole is left out)
                        text(g, f.first.c_str(), sx + pad, y, cw * 0.48f, static_cast<float>(S(22)), static_cast<float>(S(13)), kDim);
                        text(g, f.second.c_str(), sx + pad + cw * 0.4f, y, cw * 0.6f, static_cast<float>(S(22)), static_cast<float>(S(13)), kValue, gp::FontStyleRegular,
                             gp::StringAlignmentFar);
                        y += static_cast<float>(S(22));
                    }
                }
                float advice = 0;   // the height of the advice (the resolution for this card), at the bottom of the box
                if (!g_side.advice.empty()) {
                    const gp::Font &font = font_of(face_of(g_side.advice.c_str()), static_cast<float>(S(13)), gp::FontStyleRegular);
                    gp::StringFormat fmt;
                    gp::RectF out;
                    g.MeasureString(g_side.advice.c_str(), -1, &font, gp::RectF(0, 0, cw, 10000.0f), &fmt, &out);
                    advice = out.Height;
                }
                {   // the option's choices compared in a picture of the player's own game (compare.inc); it takes the advice's place in the rows
                    // that are not about the resolution when both do not fit
                    const float top = y + static_cast<float>(S(6)), end = dy + dh - static_cast<float>(S(14));
                    const float under = advice > 0 ? advice + static_cast<float>(S(18)) : 0;
                    const int set = shown && (g_tab == 1 || g_tab == 2 || g_tab == 5) ? compare::set_of_row(*shown) : -1;
                    const bool keep = set == compare::kRes || end - under - top >= static_cast<float>(S(150));
                    const float used = compare::draw(g, g_tab == 1 || g_tab == 2 || g_tab == 5 ? shown : nullptr, sx + pad, top, cw, end - (keep ? under : 0) - top);
                    if (used > 0) y = top + used;
                    if (used > 0 && !keep) advice = 0;
                }
                if (advice > 0) {
                    const float ay = std::max(y + static_cast<float>(S(12)), dy + dh - static_cast<float>(S(14)) - advice);
                    gp::Pen sep(kLine, 1.0f);
                    g.DrawLine(&sep, sx + pad, ay - static_cast<float>(S(8)), sx + side_w - pad, ay - static_cast<float>(S(8)));
                    wrap_text(g, g_side.advice.c_str(), sx + pad, ay, cw, static_cast<float>(S(13)), kAccent);
                }
                g.Restore(was);
            }
            if (g_open >= 0 && g_open < static_cast<int>(r.size())) {   // the open list, over everything
                int current = -1;
                const std::vector<std::wstring> c = choices(r[static_cast<size_t>(g_open)], current);
                const float right = px + pw - static_cast<float>(S(24));
                const float fw = static_cast<float>(S(r[static_cast<size_t>(g_open)].cheats ? 370 : r[static_cast<size_t>(g_open)].texts ? 340 : 290)), fh = rowf, pad = static_cast<float>(S(6));
                const float rowy = py + static_cast<float>(S(8)) + rowh * static_cast<float>(g_open), lines = static_cast<float>(c.size());
                const float below = rowy + (rowh + fh) / 2 + static_cast<float>(S(4)), above = rowy + (rowh - fh) / 2 - static_cast<float>(S(4));   // the field's two edges
                const float first = static_cast<float>(S(8)), last = static_cast<float>(H) - static_cast<float>(S(94));   // from the window's top to its buttons
                float ih = static_cast<float>(S(34)), lh = ih * lines + 2 * pad;
                if (below + lh > last && above - lh < first) {   // no room on either side (Volume has 11 lines; it was cut by the window's top, 25/12): closer lines, on the side with more room
                    ih = std::max(static_cast<float>(S(22)), static_cast<float>(static_cast<int>((std::max(last - below, above - first) - 2 * pad) / lines)));
                    lh = ih * lines + 2 * pad;
                }
                const float ly = std::max(first, std::min(below + lh <= last ? below : above - lh, last - lh));   // below its field, or above when there is no room
                const float lx = right - fw;
                g_hits.push_back({{0, 0, static_cast<LONG>(W), static_cast<LONG>(H)}, 1999});
                fill_round(g, lx + 2, ly + 4, fw, lh, static_cast<float>(S(10)), rgba(0, 0, 0, 90));   // shadow
                fill_round(g, lx, ly, fw, lh, static_cast<float>(S(10)), rgba(30, 34, 46));
                line_round(g, lx, ly, fw, lh, static_cast<float>(S(10)), rgba(242, 193, 78, 120));
                for (size_t k = 0; k < c.size(); ++k) {
                    const float iy = ly + pad + ih * static_cast<float>(k);
                    const bool hot = g_hover == 2000 + static_cast<int>(k) || (g_hover < 2000 && g_pick == static_cast<int>(k));
                    if (hot) fill_round(g, lx + pad, iy, fw - 2 * pad, ih, static_cast<float>(S(7)), kAccentSoft);
                    const bool chosen = r[static_cast<size_t>(g_open)].cheats ? ((g_set.cheats >> k) & 1) != 0 : static_cast<int>(k) == current;
                    if (r[static_cast<size_t>(g_open)].cheats) {   // a check box: a square, filled and ticked when on
                        const float bs = static_cast<float>(S(16)), bx = lx + static_cast<float>(S(11)), byy = iy + (ih - bs) / 2;
                        if (chosen) fill_round(g, bx, byy, bs, bs, static_cast<float>(S(3)), kAccent);
                        line_round(g, bx, byy, bs, bs, static_cast<float>(S(3)), chosen ? kAccent : rgba(255, 255, 255, 110));
                        if (chosen) text(g, L"\u2713", bx, byy - static_cast<float>(S(1)), bs, bs, static_cast<float>(S(12)), kDark, gp::FontStyleBold, gp::StringAlignmentCenter);
                    } else if (chosen) text(g, L"\u2713", lx + static_cast<float>(S(10)), iy, static_cast<float>(S(20)), ih, static_cast<float>(S(14)), kAccent, gp::FontStyleBold);
                    const Row &open = r[static_cast<size_t>(g_open)];
                    const bool bars = has_weight(open) && weight_of(open, static_cast<int>(k)) > 0 && !(open.preset && k == kPresetCustom);
                    const int bold = chosen ? gp::FontStyleBold : gp::FontStyleRegular;
                    const float room = fw - static_cast<float>(S(bars ? 34 + 36 : 44));
                    float size = static_cast<float>(S(15));
                    for (gp::RectF out; bars && size > static_cast<float>(S(12)); size -= 0.5f) {   // (a long name goes a little smaller, clear of the bars)
                        g.MeasureString(c[k].c_str(), -1, &font_of(face_of(c[k].c_str()), size, bold), gp::PointF(0, 0), &out);
                        if (out.Width <= room) break;
                    }
                    text(g, c[k].c_str(), lx + static_cast<float>(S(34)), iy, room + static_cast<float>(S(bars ? 4 : 0)), ih, size, chosen ? kValue : hot ? kTitle : kText, bold, gp::StringAlignmentNear);
#ifdef FFX_PAL
                    if (open.texts) {   // the number of its disc, and whether it is here (choosing one that is not asks for its image)
                        const int kind = std::min(static_cast<int>(k), kInternational);
                        const bool here = kind == disc_now() || have_kind(kind);
                        text(g, ((here ? std::wstring() : std::wstring(T(L"missing: ", L"falta: "))) + kSerials[kind]).c_str(), lx, iy, fw - static_cast<float>(S(14)), ih, static_cast<float>(S(12)), here ? kDim : kDanger, gp::FontStyleRegular, gp::StringAlignmentFar);
                    }
#endif
                    if (r[static_cast<size_t>(g_open)].value == &g_set.icons && k > 0) pad_glyphs(g, lx + fw - static_cast<float>(S(12)), iy + ih / 2, static_cast<float>(S(20)), static_cast<int>(k) - 1);
                    if (bars)
                        weight_bars(g, lx + fw - static_cast<float>(S(32)), iy + ih / 2, weight_of(open, static_cast<int>(k)), true);
                    g_hits.push_back({{static_cast<LONG>(lx), static_cast<LONG>(iy), static_cast<LONG>(lx + fw), static_cast<LONG>(iy + ih)}, 2000 + static_cast<int>(k)});
                }
            }
            // buttons: Default settings (link), Compile again, Play
            const float by = static_cast<float>(H) - static_cast<float>(S(86)), bh = static_cast<float>(S(52));
            const float playw = static_cast<float>(S(200)), compw = static_cast<float>(S(220));
            const float playx = px + pw_all - playw, compx = playx - static_cast<float>(S(14)) - compw;
            const bool hp = g_hover == 900, hc = g_hover == 901, hd = g_hover == 902;
            fill_round(g, playx, by, playw, bh, static_cast<float>(S(12)), hp ? rgba(255, 210, 110) : kAccent);
            text(g, T(L"Play", L"Jogar"), playx, by, playw, bh, static_cast<float>(S(20)), kDark, gp::FontStyleBold, gp::StringAlignmentCenter);
            fill_round(g, compx, by, compw, bh, static_cast<float>(S(12)), hc ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 14));
            line_round(g, compx, by, compw, bh, static_cast<float>(S(12)), g_confirm_compile ? kDanger : rgba(255, 255, 255, 60));
            static Kept<bool> built;
            const bool compiled = built.get([] { return fully_built(); });
            text(g, g_confirm_compile ? T(L"Click again to confirm", L"Clica outra vez para confirmar")
                 : (!compiled && g_skip_compile) ? T(L"Compile now", L"Compilar agora") : T(L"Compile again", L"Compilar de novo"), compx, by, compw, bh,
                 static_cast<float>(S(g_confirm_compile ? 14 : 15)),
                 g_confirm_compile ? kDanger : kText, gp::FontStyleRegular, gp::StringAlignmentCenter);
            const int changed = changed_in_tab();
            if (changed) {   // two links: every setting, and only this tab's (with how many are not the default)
                text(g, T(L"Default settings", L"Repor predefinições"), px + static_cast<float>(S(4)), by, static_cast<float>(S(240)), bh / 2, static_cast<float>(S(14)),
                     hd ? kAccent : kDim, gp::FontStyleUnderline);
                const std::wstring t = std::wstring(T(L"Reset this tab (", L"Repor esta aba (")) + std::to_wstring(changed) + L")";
                text(g, t.c_str(), px + static_cast<float>(S(4)), by + bh / 2, static_cast<float>(S(240)), bh / 2, static_cast<float>(S(14)),
                     g_hover == 907 ? kAccent : kDim, gp::FontStyleUnderline);
                g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(by + bh / 2), static_cast<LONG>(px + S(150)), static_cast<LONG>(by + bh)}, 907});
            } else
                text(g, T(L"Default settings", L"Repor predefinições"), px + static_cast<float>(S(4)), by, static_cast<float>(S(180)), bh, static_cast<float>(S(14)), hd ? kAccent : kDim,
                     gp::FontStyleUnderline);
            g_hits.push_back({{static_cast<LONG>(playx), static_cast<LONG>(by), static_cast<LONG>(playx + playw), static_cast<LONG>(by + bh)}, 900});
            g_hits.push_back({{static_cast<LONG>(compx), static_cast<LONG>(by), static_cast<LONG>(compx + compw), static_cast<LONG>(by + bh)}, 901});
            g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(by), static_cast<LONG>(px + S(150)), static_cast<LONG>(by + (changed ? bh / 2 : bh))}, 902});
            const int with = compiled ? mods_on() : 0;
            if (with) text(g, (T(L"Playing with mods: ", L"A jogar com mods: ") + std::to_wstring(with)).c_str(), px, by + bh + static_cast<float>(S(6)), pw_all, static_cast<float>(S(22)), static_cast<float>(S(12)), kAccent, gp::FontStyleBold, gp::StringAlignmentFar);
            else text(g, compiled ? T(L"The game is built for this PC.", L"O jogo já está compilado para este PC.")
                 : (g_skip_compile && program_built()) ? T(L"Effects skipped: they are compiled as they first appear (short pauses).",
                                      L"Efeitos saltados: são compilados quando aparecem pela 1.ª vez (pausas curtas).")
                        : T(L"The first Play builds the game for this PC from your disc (several minutes, only once).",
                            L"Ao jogar pela primeira vez, o jogo é compilado para este PC a partir do teu disco (vários minutos, só uma vez)."),
                 px, by + bh + static_cast<float>(S(6)), pw_all, static_cast<float>(S(22)), static_cast<float>(S(12)), kDim, gp::FontStyleRegular, gp::StringAlignmentFar);
        } else if (g_mode == kControls) {
            paint_controls(g, px, py, pw, static_cast<float>(H));
        }
        if (g_lang_open && g_mode != kPreparing) {   // the language list, under its field (top right), over everything
            const float lw = static_cast<float>(S(170)), ih = static_cast<float>(S(34)), pad = static_cast<float>(S(6));
            const float lx = static_cast<float>(W) - m - lw, ly = static_cast<float>(S(28 + 32 + 4)), lh = ih * kLangCount + 2 * pad;
            g_hits.push_back({{0, 0, static_cast<LONG>(W), static_cast<LONG>(H)}, 3099});
            fill_round(g, lx + 2, ly + 4, lw, lh, static_cast<float>(S(10)), rgba(0, 0, 0, 90));
            fill_round(g, lx, ly, lw, lh, static_cast<float>(S(10)), rgba(30, 34, 46));
            line_round(g, lx, ly, lw, lh, static_cast<float>(S(10)), rgba(242, 193, 78, 120));
            for (int l = 0; l < kLangCount; ++l) {
                const float iy = ly + pad + ih * static_cast<float>(l);
                const bool hot = g_hover == 3000 + l, on = l == g_lang;
                if (hot || on) fill_round(g, lx + pad, iy, lw - 2 * pad, ih, static_cast<float>(S(7)), hot ? kAccentSoft : rgba(255, 255, 255, 14));
                const float fw = static_cast<float>(S(27)), fh = static_cast<float>(S(18));
                draw_flag(g, l, lx + static_cast<float>(S(12)), iy + (ih - fh) / 2, fw, fh, true, false);
                text(g, lang_name(l), lx + static_cast<float>(S(48)), iy, lw - static_cast<float>(S(56)), ih, static_cast<float>(S(14)), on ? kValue : hot ? kTitle : kText,
                     on ? gp::FontStyleBold : gp::FontStyleRegular);
                g_hits.push_back({{static_cast<LONG>(lx), static_cast<LONG>(iy), static_cast<LONG>(lx + lw), static_cast<LONG>(iy + ih)}, 3000 + l});
            }
        }
        if (g_card_ask && g_mode == kSettings) {   // the question before Play (chosen_card_ok), over everything
            g_hits.push_back({{0, 0, static_cast<LONG>(W), static_cast<LONG>(H)}, 3299});
            gp::SolidBrush shade(rgba(0, 0, 0, 150));
            g.FillRectangle(&shade, 0.0f, 0.0f, static_cast<float>(W), static_cast<float>(H));
            const float dw = static_cast<float>(S(620)), pad = static_cast<float>(S(26)), cw = dw - 2 * pad;
            const float bh = static_cast<float>(S(62)), ch = static_cast<float>(S(42)), gap = static_cast<float>(S(10)), titleh = static_cast<float>(S(30));
            wchar_t body[700], play_on[240], use_it[240];
            std::swprintf(body, 700,
                          T(L"You chose %ls (integrated graphics). This PC also has %ls (a dedicated card), usually several times faster.",
                            L"Escolheste a %ls (gr\u00e1fica integrada). Este PC tamb\u00e9m tem a %ls (placa dedicada), normalmente v\u00e1rias vezes mais r\u00e1pida."),
                          g_card_weak.c_str(), g_card_strong.c_str());
            std::swprintf(play_on, 240, T(L"Play with %ls", L"Jogar com a %ls"), g_card_weak.c_str());
            std::swprintf(use_it, 240, T(L"Play with %ls", L"Jogar com a %ls"), g_card_strong.c_str());
            wchar_t title60[240] = L"", note60[240] = L"";
            if (g_ask60 >= 0) {
                const int low = std::max(g_ask60, 1);
                std::swprintf(title60, 240, T(L"60 FPS at %dx may be too much for this card", L"60 FPS a %dx pode ser de mais para esta placa"), g_ask60_now);
                if (g_ask60_ms > 0)
                    std::swprintf(body, 700, T(L"Your %ls takes about %.0f ms a picture at %dx in heavy scenes. For 60 FPS it has to be 10 ms or less.",
                                               L"A tua %ls leva cerca de %.0f ms por imagem a %dx nas cenas pesadas. Para 60 FPS tem de levar 10 ms ou menos."), g_card_weak.c_str(), g_ask60_ms, g_ask60_now);
                else
                    std::swprintf(body, 700, T(L"This is integrated graphics (%ls), and 60 FPS needs about twice the work.", L"Esta \u00e9 uma gr\u00e1fica integrada (%ls), e os 60 FPS pedem cerca do dobro do trabalho."), g_card_weak.c_str());
                std::swprintf(play_on, 240, T(L"Lower to %dx and turn on", L"Baixar para %dx e ligar"), low);
                std::swprintf(use_it, 240, T(L"Turn on anyway at %dx", L"Ligar na mesma a %dx"), g_ask60_now);
                std::swprintf(note60, 240, g_ask60 ? T(L"Recommended: at %dx it should keep up.", L"Recomendado: a %dx deve chegar.") : T(L"The lightest there is, and it may still not be enough.", L"\u00c9 o mais leve que h\u00e1, e mesmo assim pode n\u00e3o chegar."), low);
            }
            const bool moved = g_moved.why >= 0;
            if (moved) {
                const wchar_t *const was = preset_label(g_moved.from), *const is = preset_label(g_moved.to);
                std::swprintf(title60, 240, T(L"Preset changed to %ls", L"Predefinição mudada para %ls"), is);
                std::swprintf(play_on, 240, T(L"Keep %ls", L"Ficar com %ls"), is);
                std::swprintf(use_it, 240, T(L"Go back to %ls", L"Voltar a %ls"), was);
                const Card *used = used_card();
                const std::wstring card = short_card(used ? used->name : L"");
                if (g_moved.why == 5) {
                    std::swprintf(title60, 240, T(L"60 FPS turned off", L"60 FPS desligados"));
                    std::swprintf(play_on, 240, T(L"Keep it off", L"Deixar desligados"));
                    std::swprintf(use_it, 240, T(L"Turn 60 FPS on again", L"Voltar a ligar os 60 FPS"));
                    std::swprintf(body, 700, T(L"The last time you played, this PC did not keep up with 60 FPS, and the game stopped it by itself. The rest of %ls stays on.",
                                               L"Da última vez que jogaste, este PC não acompanhou os 60 FPS, e o jogo parou-os sozinho. O resto da predefinição %ls continua ligado."), is);
                } else if (g_moved.why == 6) {
                    std::swprintf(title60, 240, T(L"HD 3D world turned off", L"Mundo 3D em HD desligado"));
                    std::swprintf(play_on, 240, T(L"OK", L"OK"));
                    std::swprintf(body, 700, world_too_slow() ? T(L"The game measured your %ls: it is not fast enough for the HD 3D world. The rest of %ls stays on.",
                                                                  L"O jogo mediu a tua %ls: não é rápida que chegue para o Mundo 3D em HD. O resto da predefinição %ls continua ligado.")
                                                              : T(L"The game measured your %ls: on it, the textures of the HD 3D world come in little by little, so %ls goes without it. To have it all the same, turn it on in the HD tab, and it stays on.",
                                                                  L"O jogo mediu a tua %ls: nela, as texturas do Mundo 3D em HD vão aparecendo aos poucos, por isso a predefinição %ls passa sem ele. Se o quiseres na mesma, liga-o no separador HD, e fica ligado."), card.c_str(), is);
                } else if (g_moved.why == 1)
                    std::swprintf(body, 700, T(L"The last time you played, your %ls did not keep up with %ls, and the game went down to %dx by itself. %ls is lighter and fits it better.",
                                               L"Da última vez que jogaste, a tua %ls não acompanhou a predefinição %ls, e o jogo baixou sozinho para %dx. %ls é mais leve e serve-lhe melhor."), card.c_str(), was, kScales[kPresets[g_moved.to].scale], is);
                else if (g_moved.why == 2)
                    std::swprintf(body, 700, T(L"The game measured your %ls: it is too slow for everything %ls turns on. %ls is lighter and fits it better.",
                                               L"O jogo mediu a tua %ls: é lenta demais para tudo o que a predefinição %ls liga. %ls é mais leve e serve-lhe melhor."), card.c_str(), was, is);
                else if (g_moved.why == 3)
                    std::swprintf(body, 700, T(L"The screen is another one (%d lines): %ls is the one for it. Before, it was %ls.", L"O ecrã é outro (%d linhas): a predefinição certa para ele é %ls. Antes era %ls."), screen_lines(), is, was);
                else if (g_moved.why == 4)
                    std::swprintf(body, 700, T(L"The graphics card is another one (%ls): %ls is the one for it. Before, it was %ls.", L"A placa gráfica é outra (%ls): a predefinição certa para ela é %ls. Antes era %ls."), card.c_str(), is, was);
                else
                    std::swprintf(body, 700, T(L"The preset for this PC is now %ls. Before, it was %ls.", L"A predefinição deste PC é agora %ls. Antes era %ls."), is, was);
            }
            const bool some = g_ask_all == 2 ? films_made().count > 0 : scenery_made().count > 0, none = g_ask_all == 1 && !scenery_kind();
            if (g_ask_all == 2) {
                std::swprintf(title60, 240, T(L"All the HD films at once", L"Preparar todos os filmes em HD"));
                std::swprintf(body, 700, T(L"The game's films (43 minutes) are read from your disc, cleaned, made four times as large and kept on this PC. They take about %ls GB, and the game cannot be played while they are made. You can stop at any time: what is made stays, and the next time goes on from there.", L"Os filmes do jogo (43 minutos) s\u00e3o lidos do teu disco, limpos, aumentados quatro vezes e guardados neste PC. Ocupam cerca de %ls GB, e n\u00e3o podes jogar enquanto s\u00e3o feitos. Podes parar quando quiseres: o que estiver feito fica, e da pr\u00f3xima vez continua da\u00ed."), L"7");
                std::swprintf(play_on, 240, films_all_made() ? T(L"Look for what is missing", L"Ver se falta algum") : some ? T(L"Go on", L"Continuar") : T(L"Make them now", L"Fazer agora"));
                std::swprintf(use_it, 240, T(L"Delete the ones made", L"Apagar os que estão feitos"));
                std::swprintf(note60, 240, L"%ls", films_time().c_str());
            } else if (g_ask_all) {
                std::swprintf(title60, 240, T(L"All the HD backgrounds at once", L"Preparar todos os fundos em HD"));
                if (none) std::swprintf(body, 700, T(L"The HD scenery needs a resolution of 2x or more. Choose one in Picture first.", L"Os cenários em HD precisam de uma resolução de 2x ou mais. Escolhe primeiro uma em Imagem."));
                else
                    std::swprintf(body, 700, T(L"The game's painted backgrounds (about 3,100) are read from your disc, made sharper and kept on this PC. They take about %ls GB, and the game cannot be played while they are made. You can stop at any time: what is made stays, and the next time goes on from there.",
                                               L"Os fundos pintados do jogo (cerca de 3100) são lidos do teu disco, feitos mais nítidos e guardados neste PC. Ocupam cerca de %ls GB, e não podes jogar enquanto são feitos. Podes parar quando quiseres: o que estiver feito fica, e da próxima vez continua daí."), scenery_kind() == 2 ? L"0.5" : L"2");
                std::swprintf(play_on, 240, scenery_all_made() ? T(L"Look for what is missing", L"Ver se falta algum") : some ? T(L"Go on", L"Continuar") : T(L"Make them now", L"Fazer agora"));
                std::swprintf(use_it, 240, T(L"Delete the ones made", L"Apagar os que estão feitos"));
                std::swprintf(note60, 240, T(L"About a minute with a fast graphics card, up to 15 without a dedicated one.", L"Cerca de um minuto com uma placa rápida, até 15 sem placa dedicada."));
            }
            const bool shown3[3] = {!none, (!g_ask_all || (!none && some)) && g_moved.why != 6, !moved};
            float bodyh = 0;
            {
                const gp::Font &font = font_of(face_of(body), static_cast<float>(S(14)), gp::FontStyleRegular);
                gp::StringFormat fmt;
                fmt.SetTrimming(gp::StringTrimmingWord);
                gp::RectF out;
                g.MeasureString(body, -1, &font, gp::RectF(0, 0, cw, 10000.0f), &fmt, &out);
                bodyh = out.Height;
            }
            const float dh = pad + titleh + static_cast<float>(S(8)) + bodyh + static_cast<float>(S(18)) + static_cast<float>(shown3[0] + shown3[1]) * (bh + gap) + (shown3[2] ? ch : -gap) + pad;
            const float dx = (static_cast<float>(W) - dw) / 2, dy = std::max(static_cast<float>(S(16)), (static_cast<float>(H) - dh) / 2);
            fill_round(g, dx + 2, dy + 4, dw, dh, static_cast<float>(S(14)), rgba(0, 0, 0, 110));   // shadow
            fill_round(g, dx, dy, dw, dh, static_cast<float>(S(14)), rgba(30, 34, 46));
            line_round(g, dx, dy, dw, dh, static_cast<float>(S(14)), rgba(242, 193, 78, 120));
            float y = dy + pad;
            text(g, moved || g_ask60 >= 0 || g_ask_all ? title60 : T(L"This is not the recommended graphics card", L"Esta n\u00e3o \u00e9 a placa gr\u00e1fica recomendada"), dx + pad, y, cw, titleh,
                 static_cast<float>(S(19)), kTitle, gp::FontStyleBold);
            y += titleh + static_cast<float>(S(8));
            wrap_text(g, body, dx + pad, y, cw, static_cast<float>(S(14)), kText);
            y += bodyh + static_cast<float>(S(18));
            struct Choice { const wchar_t *label, *note; gp::Color note_c; float h; };
            Choice c3[3] = {
                {play_on, T(L"Not recommended: integrated graphics, the game may run slowly.", L"N\u00e3o recomendada: gr\u00e1fica integrada, o jogo pode ficar lento."), kDanger, bh},
                {use_it, T(L"Recommended: dedicated card. Graphics card goes back to Auto.", L"Recomendada: placa dedicada. A Placa gr\u00e1fica volta a Autom\u00e1tica."), kGood, bh},
                {T(L"Cancel", L"Cancelar"), nullptr, kText, ch}};
            if (g_ask60 >= 0) {
                c3[0].note = note60, c3[0].note_c = g_ask60 ? kGood : kValue;
                c3[1].note = T(L"The game may run slowly. The extra pictures stop by themselves if it does.", L"O jogo pode ficar lento. Se ficar, as imagens extra param sozinhas."), c3[1].note_c = kDanger;
            }
            wchar_t made[120] = L"";
            if (g_ask_all) {
                if (g_ask_all == 2) std::swprintf(made, 120, L"%ls", gb(static_cast<long long>(films_made().mb)).c_str());
                else std::swprintf(made, 120, T(L"%d pictures, %ls. The game makes them again when it needs them.", L"%d imagens, %ls. O jogo volta a fazê-las quando precisar."), scenery_made().count, gb(static_cast<long long>(scenery_made().mb)).c_str());
                c3[0].note = note60, c3[0].note_c = kGood, c3[1].note = made, c3[1].note_c = kValue;
                if (none) c3[2].label = T(L"Back", L"Voltar");
            }
            if (moved) {
                const bool down = g_moved.to < g_moved.from || g_moved.why == 5;
                c3[0].note = g_moved.why == 6 ? T(L"HD scenery and HD films stay on.", L"Os cenários e os filmes em HD continuam ligados.") : T(L"Recommended for this PC.", L"Recomendado para este PC."), c3[0].note_c = kGood;
                c3[1].note = down ? T(L"The game may run slowly. The launcher does not change it again.", L"O jogo pode ficar lento. O launcher não volta a mudar.") : T(L"The launcher does not change it again.", L"O launcher não volta a mudar.");
                c3[1].note_c = down ? kDanger : kValue;
            }
            const int good_one = moved || g_ask60 >= 0 || g_ask_all ? 0 : 1;
            const bool over = g_hover >= 3200 && g_hover <= 3202;
            for (int k = 0; k < 3; ++k) {
                if (!shown3[k]) continue;
                const Choice &o = c3[k];
                const bool hot = over ? g_hover == 3200 + k : g_card_pick == k;
                const float bx = dx + pad;
                fill_round(g, bx, y, cw, o.h, static_cast<float>(S(10)), hot ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 12));
                line_round(g, bx, y, cw, o.h, static_cast<float>(S(10)), hot ? kAccent : k == good_one ? rgba(120, 214, 150, 120) : rgba(255, 255, 255, 46), hot ? 2.0f : 1.0f);
                if (o.note) {
                    text(g, o.label, bx + static_cast<float>(S(16)), y + static_cast<float>(S(7)), cw - static_cast<float>(S(32)), static_cast<float>(S(26)),
                         static_cast<float>(S(16)), kTitle, gp::FontStyleBold);
                    text(g, o.note, bx + static_cast<float>(S(16)), y + static_cast<float>(S(33)), cw - static_cast<float>(S(32)), static_cast<float>(S(22)),
                         static_cast<float>(S(13)), o.note_c);
                } else
                    text(g, o.label, bx, y, cw, o.h, static_cast<float>(S(15)), kText, gp::FontStyleRegular, gp::StringAlignmentCenter);
                g_hits.push_back({{static_cast<LONG>(bx), static_cast<LONG>(y), static_cast<LONG>(bx + cw), static_cast<LONG>(y + o.h)}, 3200 + k});
                y += o.h + gap;
            }
        }
        if (g_mode == kPreparing) {
            const float ph = static_cast<float>(S(286));
            fill_round(g, px, py, pw, ph, static_cast<float>(S(14)), kPanel);
            line_round(g, px, py, pw, ph, static_cast<float>(S(14)), kLine);
            text(g, g_scenery_run ? g_scenery_run == 2 ? T(L"Making all the HD films", L"A fazer todos os filmes em HD") : T(L"Making all the HD scenery", L"A fazer todos os cenários em HD") : T(L"Preparing the game for this PC", L"A preparar o jogo para este PC"), px + static_cast<float>(S(26)), py + static_cast<float>(S(24)), pw - static_cast<float>(S(52)),
                 static_cast<float>(S(30)), static_cast<float>(S(20)), kTitle);
            text(g, g_scenery_run ? g_scenery_run == 2 ? T(L"The films are read from your disc, cleaned and made larger on this PC.", L"Os filmes s\u00e3o lidos do teu disco, limpos e aumentados neste PC.") : T(L"The painted backgrounds are read from your disc and made sharper on this PC.", L"Os fundos pintados são lidos do teu disco e feitos mais nítidos neste PC.") : T(L"The game's code is translated from your disc and compiled for this PC, with its spells and effects.", L"O código do jogo é traduzido do teu disco e compilado para este PC, com as magias e efeitos."), px + static_cast<float>(S(26)),
                 py + static_cast<float>(S(58)), pw - static_cast<float>(S(52)), static_cast<float>(S(22)), static_cast<float>(S(14)), kText);
            text(g, g_scenery_run ? T(L"You can stop at any time: what is made stays, and the next time goes on from there.", L"Podes parar quando quiseres: o que estiver feito fica, e da próxima vez continua daí.") : T(L"Only once (and after an update): then nothing makes the game wait while you play.", L"Só uma vez (e depois de uma atualização): depois, o jogo nunca fica à espera enquanto jogas."), px + static_cast<float>(S(26)), py + static_cast<float>(S(80)),
                 pw - static_cast<float>(S(52)), static_cast<float>(S(22)), static_cast<float>(S(14)), kDim);
            const float bx = px + static_cast<float>(S(26)), bw = pw - static_cast<float>(S(52)), byy = py + static_cast<float>(S(130)), bhh = static_cast<float>(S(14));
            fill_round(g, bx, byy, bw, bhh, bhh / 2, rgba(255, 255, 255, 22));
            const float f = g_total ? static_cast<float>(g_done) / static_cast<float>(g_total) : 0.0f;
            if (f > 0) fill_round(g, bx, byy, std::max(bhh, bw * f), bhh, bhh / 2, kAccent);
            const std::wstring line = g_prog_text.empty() ? std::wstring(T(L"Starting...", L"A começar...")) : g_prog_text;
            text(g, line.c_str(), bx, byy + static_cast<float>(S(24)), bw, static_cast<float>(S(24)), static_cast<float>(S(15)), kValue);
            const float cw = static_cast<float>(S(140)), ch = static_cast<float>(S(40));
            const float cx = px + pw - cw - static_cast<float>(S(26)), cy = py + ph - ch - static_cast<float>(S(22));
            fill_round(g, cx, cy, cw, ch, static_cast<float>(S(10)), g_hover == 903 ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 14));
            text(g, T(L"Cancel", L"Cancelar"), cx, cy, cw, ch, static_cast<float>(S(14)), kText, gp::FontStyleRegular, gp::StringAlignmentCenter);
            g_hits.push_back({{static_cast<LONG>(cx), static_cast<LONG>(cy), static_cast<LONG>(cx + cw), static_cast<LONG>(cy + ch)}, 903});
            const float sw = static_cast<float>(S(190)), sx = cx - sw - static_cast<float>(S(12));
            if (program_built() && !g_scenery_run) {
            fill_round(g, sx, cy, sw, ch, static_cast<float>(S(10)), g_hover == 906 ? rgba(255, 255, 255, 40) : rgba(255, 255, 255, 22));
            line_round(g, sx, cy, sw, ch, static_cast<float>(S(10)), kAccent);
            text(g, T(L"Skip and play", L"Saltar e jogar"), sx, cy, sw, ch, static_cast<float>(S(14)), kAccent, gp::FontStyleRegular, gp::StringAlignmentCenter);
            g_hits.push_back({{static_cast<LONG>(sx), static_cast<LONG>(cy), static_cast<LONG>(sx + sw), static_cast<LONG>(cy + ch)}, 906});
            text(g, T(L"Skipping: effects are compiled while you play, with short pauses the first time.",
                      L"Ao saltar, os efeitos são compilados durante o jogo, com pausas curtas na primeira vez."),
                 bx, byy + static_cast<float>(S(52)), bw, static_cast<float>(S(22)), static_cast<float>(S(12)), kDim);
            }
        }
    }
    for (const RECT &r : drawn) BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mem, r.left, r.top, SRCCOPY);
    g_parts.clear();
}

// FFX_LAUNCHER_SHOT=<path>: the window drawn into <path>_settings.png and <path>_progress.png, then the program ends (to look at it)
static void save_shot(const std::wstring &path) {
    RECT rc;
    GetClientRect(g_win, &rc);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bmp);
    paint(dc);
    SelectObject(dc, old);
    UINT n = 0, size = 0;
    gp::GetImageEncodersSize(&n, &size);
    std::vector<unsigned char> buffer(size ? size : 1);
    auto *codecs = reinterpret_cast<gp::ImageCodecInfo *>(buffer.data());
    gp::GetImageEncoders(n, size, codecs);
    for (UINT i = 0; i < n; ++i)
        if (std::wcscmp(codecs[i].MimeType, L"image/png") == 0) {
            gp::Bitmap picture(bmp, nullptr);
            picture.Save(path.c_str(), &codecs[i].Clsid, nullptr);
        }
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

// a folder picker for the HD texture pack: the folder must hold the pack's textures_index.tsv
// A disc image anywhere (any drive or folder): only the version this program was made from is taken.
#ifdef FFX_PAL
static std::wstring pick_disc(HWND owner, int kind) {   // the image of one disc in particular (kDiscNames); empty: none was chosen
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    const COMDLG_FILTERSPEC types[2] = {{T(L"Disc images (*.iso)", L"Imagens de disco (*.iso)"), L"*.iso"}, {T(L"All files", L"Todos os ficheiros"), L"*.*"}};
    dialog->SetFileTypes(2, types);
    dialog->SetTitle((std::wstring(T(L"Choose the image of ", L"Escolhe a imagem de ")) + kDiscNames[kind]).c_str());
    std::wstring file;
    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) file = path, CoTaskMemFree(path);
            item->Release();
        }
    }
    dialog->Release();
    if (!file.empty() && kind_of(file) != kind) {
        MessageBoxW(owner, (std::wstring(T(L"This image is another disc. The one needed is:\n\n", L"Esta imagem é de outro disco. O que é preciso é:\n\n")) + kDiscNames[kind]).c_str(), L"FFX Recomp", MB_ICONWARNING);
        file.clear();
    }
    return file;
}
static void bring_disc() {   // the disc in use was built before: its program comes back at once (build_game.inc bring_program)
    const Disc *disc = the_disc();
    std::vector<unsigned char> elf;
    if (!disc || program_built() || !read_disc_file(disc_arg(), disc->program, elf)) return;
    compare::stop();   // (it runs the program that goes aside)
    bring_program(build_stamp(crc32_of(elf.data(), elf.size())), elf, g_dir + L"\\sdk\\game" + disc->sdk);
}
static void choose_text(int k) {   // the language of the texts: its disc, found or asked for
    const int kind = std::min(k, kInternational);
    if (disc_now() != kind) {
        const HaveDisc *h = have_kind(kind);
        const std::wstring path = h ? h->path : pick_disc(g_win, kind);
        if (path.empty()) return;
        g_iso = !g_disc.empty() && path == g_dir + L"\\games\\ffx\\" + g_disc ? std::wstring() : path;
        save_iso();
        have_discs(true);
        bring_disc();
    }
    if (kind == kInternational) g_set.ja_text = k == 5;
}
static void choose_voices(int k) {   // their disc: 0 choose it, 1 none (or away with the copy)
    if (k == 0) {
        const std::wstring path = pick_disc(g_win, kFirstJapanese);
        if (!path.empty()) g_voices_iso = path;
    } else if (voices_copied()) DeleteFileW(voices_copy().c_str());
    else g_voices_iso.clear();
    have_discs(true);
}
static void voices_changed() {   // Japanese chosen: its disc is asked for when it was not found
    if (g_set.voices && voices_source().empty()) choose_voices(0);
}
#else
static void bring_disc() {}
static void choose_text(int) {}
static void choose_voices(int) {}
static void voices_changed() {}
#endif
static bool choose_iso(HWND owner) {
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return false;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    const COMDLG_FILTERSPEC types[2] = {{T(L"Disc images (*.iso)", L"Imagens de disco (*.iso)"), L"*.iso"}, {T(L"All files", L"Todos os ficheiros"), L"*.*"}};
    dialog->SetFileTypes(2, types);
    dialog->SetTitle(T(L"The game's disc image (.iso)", L"A imagem do disco do jogo (.iso)"));
    bool chosen = false;
    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                const std::wstring file = path;
                CoTaskMemFree(path);
                if (right_disc(file)) {
                    g_iso = file;
                    save_iso();
                    bring_disc();
                    chosen = true;
#ifdef FFX_PAL
                } else if (kind_of(file) == kFirstJapanese) {   // (it has the first edition of the game: only its voices are used)
                    g_voices_iso = file;
                    MessageBoxW(owner, T(L"The first Japanese disc (SLPS-25050) only gives its voices: it was kept for them. The game itself comes from a European disc or from International.", L"O primeiro disco japonês (SLPS-25050) só dá as vozes: ficou guardado para elas. O jogo em si vem de um disco europeu ou do International."), L"FFX Recomp", MB_ICONINFORMATION);
#endif
                } else
                    MessageBoxW(owner, (T(L"This is not the disc of ", L"Este não é o disco de ") + std::wstring(kWrongDisc) +
                                        T(L".\n\nThis program was made from that version: other versions do not work with it.",
                                          L".\n\nEste programa foi feito a partir dessa versão e não funciona com outras.")).c_str(),
                                L"FFX Recomp", MB_ICONWARNING);
            }
            item->Release();
        }
    }
    dialog->Release();
    return chosen;
}

static void choose_textures() {
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(T(L"The folder of the HD texture pack", L"A pasta do pack de texturas HD"));
    if (SUCCEEDED(dialog->Show(g_win))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                const std::wstring folder = path;
                CoTaskMemFree(path);
                const auto any = [&](const wchar_t *pattern) {
                    WIN32_FIND_DATAW fd;
                    const HANDLE h = FindFirstFileW((folder + pattern).c_str(), &fd);
                    if (h == INVALID_HANDLE_VALUE) return false;
                    FindClose(h);
                    return true;
                };
                // this runtime's packs (textures_index.tsv) and PCSX2's (its "replacements" folder, or the .dds / .png files in it)
                if (exists(folder + L"\\textures_index.tsv") || exists(folder + L"\\replacements") || any(L"\\*.dds") || any(L"\\*.png")) g_textures = folder;
                else
                    MessageBoxW(g_win,
                                T(L"This folder has no texture pack.\n\nChoose a PCSX2 pack's \"replacements\" folder, or a pack with its textures_index.tsv.",
                                  L"Esta pasta não tem um pack de texturas.\n\nEscolhe a pasta \"replacements\" de um pack do PCSX2, ou um pack com o seu textures_index.tsv."),
                                L"FFX Recomp", MB_ICONWARNING);
            }
            item->Release();
        }
    }
    dialog->Release();
}

// The Frame rate row: 0 the original 50 Hz, 1 60 FPS (pictures in between, the game at its own 50 Hz), 2 60 Hz (the game itself faster)
static void set_rate(int k) {
    if (const int now = kScales[scale_index()]; k == 1 && !g_set.fps60 && best_60() < now) {   // it would not keep up: ask first; until the answer nothing changes
        const Card *c = used_card();
        g_ask60 = best_60(), g_ask60_now = now, g_ask60_ms = heavy_ms(now);
        g_card_weak = short_card(c ? c->name : L"");
        g_card_ask = true, g_card_pick = 0, g_open = -1, g_lang_open = false, g_hover = -1;
        return;
    }
    if (k == 1) try_60_again();
    g_set.fps60 = k == 1, g_set.hz60 = k == 2;
}
static void open_list(int row);
static void step(int row, int dir) {
    const std::vector<Row> r = rows();
    if (row < 0 || row >= static_cast<int>(r.size())) return;
    if (r[row].controls) {   // the keyboard page
        g_mode = kControls;
        g_capture = -1;
        g_confirm_keys = false;
        g_key_msg.clear();
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (r[row].cheats) {
        open_list(row);
        return;
    }
    if (r[row].mods_folder) {
        open_mods_folder();
        return;
    }
    if (r[row].steam && !r[row].value) {
        if (r[row].steam < 3) steam_saves(r[row].steam == 1);
        else if (dir < 0) keep_steam_folder({});
        else choose_steam_folder();
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (r[row].copy) {
        if (!voices_whole() && voices_disc().empty()) choose_voices(0);   // (a copy without the films, and its disc is not here any more: asked for)
        start_copying();
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (r[row].texts) {   // (only among the discs there are: the list offers the others)
#ifdef FFX_PAL
        for (int i = 1, n = static_cast<int>(r[row].values.size()); i < n; ++i) {
            const int k = (*r[row].value + dir * i + n * n) % n, kind = std::min(k, kInternational);
            if (kind != disc_now() && !have_kind(kind)) continue;
            choose_text(k);
            break;
        }
#endif
        save_settings();
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (r[row].scenery) {   // all the HD scenery: ask first
        scenery_made(true);
        g_ask_all = 1, g_card_ask = true, g_card_pick = 0, g_open = -1, g_lang_open = false, g_hover = -1;
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (r[row].films) {   // all the HD films: the same
        films_made(true);
        g_ask_all = 2, g_card_ask = true, g_card_pick = 0, g_open = -1, g_lang_open = false, g_hover = -1;
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (r[row].iso) {
        if (dir < 0) {  // back to the image in games\ffx (when there is one)
            if (!g_disc.empty()) {
                g_iso.clear();
                save_iso();
                bring_disc();
            }
        } else choose_iso(g_win);
    } else if (r[row].voices_iso) {
        if (dir > 0) choose_voices(0);
    } else if (r[row].folder) {
        if (dir < 0) g_textures.clear();
        else choose_textures();
    } else if (r[row].preset) {
        const int p = g_preset_shown;
        apply_preset(p == kPresetCustom ? (dir > 0 ? 0 : kPresetDeck) : (p + dir + kPresetCustom) % kPresetCustom);
#ifdef FFX_PAL
    } else if (r[row].toggle == &g_set.bonus_en && !g_set.voices) {   // (dimmed: only with the Japanese voices)
#endif
    } else if (r[row].toggle) {
        *r[row].toggle = !*r[row].toggle;
        if (r[row].toggle == &g_set.world_hd) keep_world(g_set.world_hd && slow_card());
        if (r[row].toggle == &g_set.hd) g_set.hd_auto = false;
        if (r[row].toggle == &g_set.hd && !g_set.hd) g_set.world_hd = false;   // the 3D world goes through the network of the scenery: the two go together
        if (r[row].toggle == &g_set.world_hd && g_set.world_hd && !g_set.hd && !processor_graphics()) g_set.hd = true, g_set.hd_auto = false;
    } else if (r[row].rate) {
        const int n = static_cast<int>(r[row].values.size());   // (two with the 60 Hz disc)
        set_rate((g_set.rate + dir + n) % n);
    }
    else {
        const int n = static_cast<int>(r[row].values.size());
        if (r[row].value) *r[row].value = (*r[row].value + dir + n) % n;
        else set_look_index((look_index() + dir + n) % n);
        if (r[row].value == &g_set.letters) g_set.letters_auto = false;
    }
    save_settings();
    InvalidateRect(g_win, nullptr, FALSE);
}

// ---- building the game (this program with --prepare, no window): its stdout says "progress <0..1> <text>" (build_game.inc)
struct Reader { HANDLE pipe; };
static DWORD WINAPI read_progress(void *arg) {
    Reader *r = static_cast<Reader *>(arg);
    std::string line;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(r->pipe, buf, sizeof buf, &got, nullptr) && got) {
        for (DWORD i = 0; i < got; ++i) {
            if (buf[i] != '\n') { line += buf[i]; continue; }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            double f = 0;
            int n = 0;
            if (std::sscanf(line.c_str(), "progress %lf %n", &f, &n) >= 1)
                PostMessageW(g_win, WM_APP, static_cast<WPARAM>(f * 1000.0 + 0.5), reinterpret_cast<LPARAM>(new std::wstring(from_utf8(line.substr(n)))));
            else if (line.rfind("error ", 0) == 0)
                PostMessageW(g_win, WM_APP + 2, 0, reinterpret_cast<LPARAM>(new std::wstring(from_utf8(line.substr(6)))));
            line.clear();
        }
    }
    CloseHandle(r->pipe);
    delete r;
    PostMessageW(g_win, WM_APP + 1, 0, 0);
    return 0;
}

static bool start_prepare() {
    compare::stop();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) return false;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    wchar_t self[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(sizeof self / sizeof self[0]));
    const std::wstring exe(self, n);
    std::wstring line = L"\"" + exe + L"\" --prepare --this-disc \"--game=" + disc_arg() + L"\" --data \"" + g_data + L"\"" + (g_skip_compile ? L" --program-only" : L"");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_end;
    si.hStdError = write_end;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                                        g_dir.c_str(), &si, &pi);
    CloseHandle(write_end);
    if (!started) { CloseHandle(read_end); return false; }
    CloseHandle(pi.hThread);
    g_child = pi.hProcess;
    g_done = g_total = 0;
    g_prog_text.clear();
    g_prog_error.clear();
    g_cancelled = false;
    g_mode = kPreparing;
    CloseHandle(CreateThread(nullptr, 0, read_progress, new Reader{read_end}, 0, nullptr));
    InvalidateRect(g_win, nullptr, FALSE);
    return true;
}

// The game, started with the settings: from the window (play) or for Recomp Launcher (--play). Returns its exit code (or -1: not started).
static long run_game(bool wait_and_report, bool only_environment = false) {   // (only_environment: what the game is told, for the test of pc_test.inc)
    compare::stop();   // (the program that makes the comparison pictures must be gone before the game starts)
    save_settings();
    const std::wstring exe = game_program();
    move_to_savefiles();
    make_dirs(cache_dir());
    std::wstring command = L"\"" + exe + L"\" --disc \"" + disc_arg() + L"\" --window --game-dir \"" + cache_dir() + L"\" --memcard \"" + saves_dir() + L"\\ffx.ps2\"";
#ifdef FFX_PAL
    // always said: a save state keeps the refresh it was made at, and without --pal one made at 60 Hz brought 60 Hz back to a 50 Hz game
    command += g_set.hz60 || ntsc_disc() ? L" --ntsc" : L" --pal";
    SetEnvironmentVariableW(L"PS2_DISC_HZ", ntsc_disc() ? L"60" : nullptr);   // (the game's own refresh: 60 FPS goes with it)
    SetEnvironmentVariableW(L"PS2_CONFIRM", ntsc_disc() ? L"circle" : nullptr);   // (as in Japan: the circle confirms, the cross cancels)
    SetEnvironmentVariableW(L"PS2_HOST_FLAG3", ntsc_disc() && !g_set.ja_text ? L"1" : nullptr);   // (a new game's first questions in English, the one about the language too: this disc asks them in Japanese)
    {   // the voices of the first Japanese disc: always said to the game when they are there, the quick menu switches them
        const std::wstring rules = rules_file(L"voices", L"voices.txt"), from = exists(rules) ? voices_source() : std::wstring();
        SetEnvironmentVariableW(L"PS2_VOICES_FILE", from.empty() ? nullptr : rules.c_str());
        SetEnvironmentVariableW(L"PS2_VOICES_DISC", from.empty() ? nullptr : from.c_str());
        SetEnvironmentVariableW(L"PS2_VOICES", g_set.voices && !from.empty() ? L"1" : nullptr);
        SetEnvironmentVariableW(L"PS2_VOICES_BONUS", g_set.bonus_en ? L"1" : nullptr);
    }
    const std::wstring fixes = rules_file(L"fixes", L"fixes.txt");   // mistakes in the data of an edition that a later one corrected (only the Japanese disc has them)
    SetEnvironmentVariableW(L"PS2_FIXES_FILE", GetFileAttributesW(fixes.c_str()) != INVALID_FILE_ATTRIBUTES ? fixes.c_str() : nullptr);
#endif
    SetEnvironmentVariableW(L"PS2_GPU_BACKEND", g_set.api ? L"dx12" : L"vulkan");
    SetEnvironmentVariableW(L"PS2_SCALE_CARD", used_card() ? std::to_wstring(kScales[card_class()]).c_str() : nullptr);   // the highest resolution for this card: Auto and the presets go by it in the quick menu too
    SetEnvironmentVariableW(L"PS2_WORLD_CARD", no_world() ? L"0" : nullptr);   // measured, and not fast enough for the HD 3D world: the quick menu's presets go without it too
    SetEnvironmentVariableW(L"PS2_LANG", from_utf8(lang_code(g_lang)).c_str());   // the game's quick menu (F1) and key card in the launcher's language
    // the game's own texts (its Game options) in French, Spanish and German (keymap.cpp tr)
    SetEnvironmentVariableW(L"PS2_FONT_JA", exists(fonts_folder() + L"\\ja-regular.ttf") ? fonts_folder().c_str() : nullptr);   // (the quick menu's letters in Japanese)
    const std::wstring lang_file = g_dir + L"\\assets\\cheats\\options_lang.tsv";
    SetEnvironmentVariableW(L"PS2_LANG_FILE", GetFileAttributesW(lang_file.c_str()) != INVALID_FILE_ATTRIBUTES ? lang_file.c_str() : nullptr);
    SetEnvironmentVariableW(L"PS2_TEX_OVERRIDE_DIR", g_textures.empty() ? nullptr : g_textures.c_str());
    const std::wstring mods = mods_list();
    SetEnvironmentVariableW(L"PS2_MODS", mods.empty() ? nullptr : mods.c_str());
    {   // HD scenery: its network comes with the game, the pictures made with it stay in the player's cache folder
        const std::wstring net = g_dir + L"\\assets\\effects\\hd-scenery.net";
        SetEnvironmentVariableW(L"PS2_HD_SCENERY_NET", GetFileAttributesW(net.c_str()) != INVALID_FILE_ATTRIBUTES ? net.c_str() : nullptr);
        SetEnvironmentVariableW(L"PS2_HD_SCENERY_DIR", (g_data + L"\\cache\\hd_scenery").c_str());
        // the films made beforehand, when there are any
        SetEnvironmentVariableW(L"PS2_HD_FILMS_DIR", films_here() && films_made(true).count > 0 ? films_dir().c_str() : nullptr);
    }
    // the game's letters and numbers drawn again (gpu.cpp load_letters): used at 2x and up, as keys.ini "hd_letters" says (auto: with any of the HD options)
    const std::wstring letters = rules_file(L"letters", L"letters.txt");
    SetEnvironmentVariableW(L"PS2_HD_LETTERS_FILE", GetFileAttributesW(letters.c_str()) != INVALID_FILE_ATTRIBUTES ? letters.c_str() : nullptr);
    SetEnvironmentVariableW(L"PS2_VU_CXX", compiler_exe().c_str());   // the compiler that comes with the game, for what is first seen while playing
    // the Xbox button icons (gpu.cpp load_button_overlays) come with the game in assets\buttons\xbox: the game's folder (cache) has none
    const std::wstring icons = g_dir + L"\\assets\\buttons\\xbox";
    SetEnvironmentVariableW(L"PS2_BUTTON_ICONS", GetFileAttributesW(icons.c_str()) != INVALID_FILE_ATTRIBUTES ? icons.c_str() : nullptr);
#ifdef FFX_PAL
    // 16:9: the game's HUD textures (gs.cpp wide_hud), and what else the wide picture needs to know of the game (system.cpp WideRules)
    SetEnvironmentVariableW(L"PS2_WIDE_HUD_TBP", L"3200-3FFF");
    const std::wstring wide = rules_file(L"widescreen", L"rules.txt");
    SetEnvironmentVariableW(L"PS2_WIDE_RULES", GetFileAttributesW(wide.c_str()) != INVALID_FILE_ATTRIBUTES ? wide.c_str() : nullptr);
#endif
    // Recomp Achievements (system.cpp): the recomp's id and version for the launcher; it does nothing unless RecompLauncher started the game
    std::string ver = read_text(g_dir + L"\\VERSION");
    while (!ver.empty() && (ver.back() == '\n' || ver.back() == '\r' || ver.back() == ' ')) ver.pop_back();
    SetEnvironmentVariableW(L"PS2_ACH_ID", nullptr);
    SetEnvironmentVariableW(L"PS2_ACH_VERSION", from_utf8(ver).c_str());
    // the achievement events' rules on the RAM (system.cpp achievements::events) come with the game in assets\achievements
    const std::wstring events = rules_file(L"achievements", L"events.txt");
    SetEnvironmentVariableW(L"PS2_ACH_EVENTS", GetFileAttributesW(events.c_str()) != INVALID_FILE_ATTRIBUTES ? events.c_str() : nullptr);
    SetEnvironmentVariableW(L"PS2_ACH_SEEN", (saves_dir() + L"\\achievements.txt").c_str());   // which of them were seen, in any save or session: the platinum needs them all
    // the Cheats switched on (system.cpp cheats::), with their rules from assets\cheats
    std::wstring on;
    for (int i = 0; i < kCheatCount; ++i)
        if ((g_set.cheats >> i) & 1) on += (on.empty() ? L"" : L",") + from_utf8(kCheats[i].name);
    if (g_set.no_battles) on += (on.empty() ? L"" : L",") + std::wstring(L"noenc");   // (not a cheat, by the same way)
    const std::wstring cheat_rules = rules_file(L"cheats", L"cheats.txt");
    SetEnvironmentVariableW(L"PS2_CHEATS", on.empty() ? nullptr : on.c_str());
    // Al Bhed subtitles translated: host flag 1, which switches the game's test of the primers found (patches/widescreen.toggles) as if
    // all were found, for the text only: the save keeps its primers, and the letters show in the colour of translated Al Bhed
    SetEnvironmentVariableW(L"PS2_HOST_FLAG1", g_set.albhed_text ? L"1" : nullptr);
    // Skip films: host flag 2, for the game's window only (nothing in the translation reads it)
    SetEnvironmentVariableW(L"PS2_HOST_FLAG2", g_set.film_skip ? L"1" : nullptr);
    // the rules always go to the game (also with none on): the quick menu's Game options switch the Cheats while the game runs
    SetEnvironmentVariableW(L"PS2_CHEATS_FILE", GetFileAttributesW(cheat_rules.c_str()) == INVALID_FILE_ATTRIBUTES ? nullptr : cheat_rules.c_str());
    // the game's options for the quick menu's Game options page (King, 19/12: from a Steam shortcut the launcher is never seen); the
    // same ones as here, written to keys.ini by the game when they are switched there
    const std::wstring game_options = g_dir + L"\\assets\\cheats\\options.txt";
    SetEnvironmentVariableW(L"PS2_GAME_OPTIONS", GetFileAttributesW(game_options.c_str()) != INVALID_FILE_ATTRIBUTES ? game_options.c_str() : nullptr);
    // the film skip (Triangle twice while a film plays): where the game keeps the frame of the film it shows
    const std::wstring film = rules_file(L"film", L"film.txt");
    SetEnvironmentVariableW(L"PS2_FILM_FILE", GetFileAttributesW(film.c_str()) != INVALID_FILE_ATTRIBUTES ? film.c_str() : nullptr);
    // the names of the five discs' saves: each disc shows, loads and saves over the ones the others made (engine iop/save_names.hpp)
    const std::wstring save_names = g_dir + L"\\assets\\saves\\saves.txt";
    SetEnvironmentVariableW(L"PS2_SAVE_NAMES", GetFileAttributesW(save_names.c_str()) != INVALID_FILE_ATTRIBUTES ? save_names.c_str() : nullptr);
    // the versions of the draw program the game uses (gpu.cpp warm_variants): built at the start beside the game, so the first battle
    // entry after an update does not wait for them (21/12)
    const std::wstring variants = g_dir + L"\\assets\\effects\\gpu-variants.txt";
    SetEnvironmentVariableW(L"PS2_GPU_VARIANT_LIST", GetFileAttributesW(variants.c_str()) != INVALID_FILE_ATTRIBUTES ? variants.c_str() : nullptr);
    // the game's window and taskbar button get the game's icon (the program built on this PC has none of its own)
    const std::wstring icon = g_dir + L"\\assets\\icon\\game.ico";
    SetEnvironmentVariableW(L"PS2_WINDOW_ICON", GetFileAttributesW(icon.c_str()) != INVALID_FILE_ATTRIBUTES ? icon.c_str() : nullptr);
    // launcher.ini "diagnostics = on": the game's log also says which frames took long and where the game was then
    // (PS2_HITCH_LOG, PS2_STALL_TRACE), to find the cause of a slowdown
    std::string v;
    if (ini_get(read_text(launcher_ini()), "diagnostics", v) && (v == "on" || v == "1")) {
        SetEnvironmentVariableW(L"PS2_HITCH_LOG", L"50");
        SetEnvironmentVariableW(L"PS2_STALL_TRACE", L"80");
    }
    // The effects not compiled yet ("Skip and play", or RecompLauncher's setup, which builds the program only): they are compiled beside
    // the game, by the game's program in a second process (one build at a time, below normal priority), and the game loads each one as it
    // is made (PS2_EE_LIVE_RESCAN); "Compiling effects 120/563" shows in its corner (PS2_PRE_PROGRESS). Closing the game stops it: what is
    // made stays, and the next start goes on from there.
    const bool beside = program_built() && !effects_compiled(cache_dir());
    const std::wstring progress_file = cache_dir() + L"\\ee-live\\pre-progress.txt";
    DeleteFileW(progress_file.c_str());
    DeleteFileW((cache_dir() + L"\\ee-live\\pre-pace.txt").c_str());   // (the game's word on how fast: window.cpp set_pace)
    SetEnvironmentVariableW(L"PS2_EE_LIVE_RESCAN", beside ? L"1" : nullptr);
    SetEnvironmentVariableW(L"PS2_PRE_PROGRESS", beside ? progress_file.c_str() : nullptr);
    static const bool asked = GetEnvironmentVariableW(L"PS2_PREPARE", nullptr, 0) > 0;   // (from outside: left as it is)
    if (!asked) SetEnvironmentVariableW(L"PS2_PREPARE", nullptr);
    if (!prepares_first()) SetEnvironmentVariableW(L"PS2_PREPARE", L"0");
    if (only_environment) return 0;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, g_dir.c_str(), &si, &pi)) return -1;
    CloseHandle(pi.hThread);
    if (g_win) ShowWindow(g_win, SW_HIDE);
#ifdef FFX_PAL
    g_game_on = true;
#endif
    const ULONGLONG began = GetTickCount64();
    if (beside) {
        HANDLE game = nullptr;
        DuplicateHandle(GetCurrentProcess(), pi.hProcess, GetCurrentProcess(), &game, SYNCHRONIZE, FALSE, 0);
        const bool waits = prepares_first();   // (the game shows how far they are, and waits)
        std::thread([game, exe, waits] {
            // after the game's own start (it clears the cache's unfinished work folders when it starts)
            if (!game || WaitForSingleObject(game, waits ? 5000 : 20000) != WAIT_TIMEOUT) return;
            const std::wstring compiler_bin = g_dir + L"\\compiler\\bin";
            wchar_t path_now[32768];
            const DWORD pn = GetEnvironmentVariableW(L"PATH", path_now, 32768);
            Proc p;
            if (!start_proc(p, exe, L"--disc " + q(disc_arg()) + L" --game-dir " + q(cache_dir()),
                            {L"PS2_EE_LIVE=1", L"PS2_EE_LIVE_PRETRANSLATE=1", L"PS2_EE_LIVE_PRE_BG=1", L"PS2_EE_LIVE_RESCAN=", L"PS2_VU_LIVE_PRIORITY=low",
                             L"PS2_EE_LIVE_PRE_ORDER=" + g_dir + L"\\assets\\effects\\pre-order.txt",   // the effects the game needs first, first (made from replays of a whole game)
                             L"SDL_AUDIODRIVER=dummy", L"PS2_VU_CXX=" + compiler_exe(), L"PATH=" + compiler_bin + L";" + std::wstring(path_now, pn < 32768 ? pn : 0)}))
                return;
            std::FILE *log = _wfopen((saves_dir() + L"\\logs\\compile_beside.log").c_str(), L"w");
            finish(p, [log](const std::string &l) { if (log) { std::fprintf(log, "%s\n", l.c_str()); std::fflush(log); } });
            if (log) std::fclose(log);
        }).detach();
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    if (beside) TerminateJobObject(build_job(), 0);   // the compiling beside the game ends with it (and its compilers)
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (wait_and_report && code != 0 && GetTickCount64() - began < 15000) {
        const std::wstring t = T(L"The game ended with code ", L"O jogo terminou com o código ") + std::to_wstring(code) +
                              T(L".\n\nIts log is in:\n", L".\n\nO registo está em:\n") + saves_dir() + L"\\logs";
        MessageBoxW(nullptr, t.c_str(), L"FFX Recomp", MB_ICONWARNING);
    }
    return static_cast<long>(code);
}
// A card inside the processor chosen by hand in the Graphics card row while this PC has a dedicated one (23/12, a GTX 1050 laptop whose
// game crawled even at 1x): the launcher asks before the game starts, in its own window over everything (paint; a Windows message box
// has no colours and only Yes/No, which testers found unclear): play with it anyway (in red: not recommended), play with the dedicated
// card (in green: recommended; Graphics card goes back to Auto, which takes it), or back to the launcher. Words players know: integrated
// graphics and dedicated card ("inside the processor" confused a tester).
static bool chosen_card_ok() {
    const std::vector<Card> &list = cards();
    if (g_set.gpu <= 0 || g_set.gpu > static_cast<int>(list.size())) return true;
    const Card &chosen = list[static_cast<size_t>(g_set.gpu - 1)];
    if (!chosen.inside) return true;
    const Card *faster = nullptr;
    for (const Card &c : list)
        if (!c.inside && (!faster || c.own_mb > faster->own_mb)) faster = &c;
    if (!faster) return true;
    g_card_weak = short_card(chosen.name), g_card_strong = short_card(faster->name);
    g_card_ask = true, g_card_pick = 1, g_open = -1, g_lang_open = false, g_hover = -1;
    if (g_win) InvalidateRect(g_win, nullptr, FALSE);
    return false;
}
#include "pc_test.inc"   // the test of a PC that runs by itself, where there is a test.txt
static void launch() {
    if (pc_test::wanted() && pc_test::run()) {
        if (g_win) ShowWindow(g_win, SW_SHOW), SetForegroundWindow(g_win);
        return;
    }
    if (run_game(true) < 0) {
        MessageBoxW(g_win, T(L"Could not start the game's program (recompdata\\build\\ps2run.exe).", L"Não foi possível iniciar o programa do jogo (recompdata\\build\\ps2run.exe)."),
                    L"FFX Recomp", MB_ICONERROR);
        if (g_win) ShowWindow(g_win, SW_SHOW);
        return;
    }
#ifdef FFX_PAL
    for (int i = 0; g_copying >= 0 && i < 1200; ++i) Sleep(100);   // (a copy of the voices still going on ends first: two minutes at most)
#endif
    DestroyWindow(g_win);
}
static void play() {
    if (!chosen_card_ok()) return;
    launch();
}
// All the HD scenery (gpu.cpp make_all): the game's program with no window, on the graphics card and at the resolution chosen; it writes how far it is to a file, and ends with 0 (done), 3 (the
// disc could not be read), 4 (the disk is full), 5 (not needed: this card makes them as they appear)
static std::wstring scenery_tmp() { return cache_dir() + L"\\scenery-run"; }
static DWORD WINAPI watch_scenery(void *arg) {
    Proc *p = static_cast<Proc *>(arg);
    const std::wstring file = scenery_tmp() + L"\\progress.txt";
    const bool films = g_scenery_run == 2;
    const ULONGLONG began = GetTickCount64();
    double first = -1;
    ULONGLONG first_at = 0;
    for (;;) {
        const bool ended = drain(*p);
        double done = 0, all = 0;
        unsigned at = 0, count = 0;
        if (std::sscanf(read_text(file).c_str(), "%lf %lf %u %u", &done, &all, &at, &count) == 4 && all > 0) {
            const double f = std::min(1.0, done / all);
            const ULONGLONG now = GetTickCount64();
            if (first < 0) first = f, first_at = now;
            wchar_t t[200], left[100] = L"";
            if (now - first_at > 3000 && f > first + 0.005) {
                const double s = (now - first_at) / 1000.0 * (1.0 - f) / (f - first);
                if (s >= 6000) std::swprintf(left, 100, T(L"  \u00b7  about %d hours left", L"  \u00b7  faltam cerca de %d horas"), static_cast<int>(s / 3600 + 0.5));
                else if (s >= 90) std::swprintf(left, 100, T(L"  \u00b7  about %d minutes left", L"  \u00b7  faltam cerca de %d minutos"), static_cast<int>(s / 60 + 0.5));
                else std::swprintf(left, 100, T(L"  \u00b7  about %d seconds left", L"  \u00b7  faltam cerca de %d segundos"), static_cast<int>(s / 5 + 1) * 5);
            }
            std::swprintf(t, 200, films ? T(L"Film %u of %u", L"Filme %u de %u") : T(L"Picture %u of %u", L"Imagem %u de %u"), at, count);
            PostMessageW(g_win, WM_APP, static_cast<WPARAM>(f * 1000.0), reinterpret_cast<LPARAM>(new std::wstring(std::wstring(t) + left)));
        } else if (GetTickCount64() - began < 60000)
            PostMessageW(g_win, WM_APP, 0, reinterpret_cast<LPARAM>(new std::wstring(T(L"Reading the disc...", L"A ler o disco..."))));
        if (WaitForSingleObject(p->process, ended ? 1000 : 200) == WAIT_OBJECT_0) break;
    }
    drain(*p);
    make_dirs(saves_dir() + L"\\logs");
    write_text(saves_dir() + (films ? L"\\logs\\hd_films.log" : L"\\logs\\hd_scenery.log"), p->text);
    CloseHandle(p->out);
    delete p;   // (its process is g_child: closed at WM_APP + 1)
    PostMessageW(g_win, WM_APP + 1, 0, 0);
    return 0;
}
static bool start_making(int what) {   // 1 the scenery, 2 the films
    compare::stop();
    save_settings();
    const std::wstring tmp = scenery_tmp();
    remove_tree(tmp);
    make_dirs(tmp);
    make_dirs(what == 2 ? films_dir() : scenery_dir());
    std::string keys = read_text(keys_path());
    keys = ini_set(keys, "scale", "scale = " + std::to_string(what == 2 ? 1 : kScales[scale_index()]));
    std::vector<std::wstring> env = {L"PS2_MODS=", L"PS2_MODS_DUMP=", L"PS2_WINDOW_HIDDEN=1", L"SDL_AUDIODRIVER=dummy", L"PS2_EE_LIVE=1", L"PS2_HD_SCENERY_NET=" + g_dir + L"\\assets\\effects\\hd-scenery.net", L"PS2_HD_SCENERY_DIR=" + scenery_dir(),
                                     std::wstring(L"PS2_GPU_BACKEND=") + (g_set.api ? L"dx12" : L"vulkan")};
    if (what == 2) for (const std::wstring &v : {std::wstring(L"PS2_HD_SCENERY=0"), std::wstring(L"PS2_HD_TEXTURES=0"), std::wstring(L"PS2_FILM_HD=2"), L"PS2_HD_FILMS_ALL=" + disc_arg(), L"PS2_HD_FILMS_DIR=" + films_dir(), L"PS2_HD_FILMS_PROGRESS=" + tmp + L"\\progress.txt"}) env.push_back(v);
    else for (const std::wstring &v : {std::wstring(L"PS2_HD_SCENERY=1"), L"PS2_HD_SCENERY_ALL=" + disc_arg(), L"PS2_HD_SCENERY_PROGRESS=" + tmp + L"\\progress.txt"}) env.push_back(v);
    write_text(tmp + L"\\keys.ini", keys);
    Proc *p = new Proc;
    if (!start_proc(*p, game_program(), L"--disc " + q(disc_arg()) + (ntsc_disc() ? L" --window --ntsc --game-dir " : L" --window --pal --game-dir ") + q(cache_dir()) + L" --memcard " + q(tmp + L"\\card.ps2") + L" --quick-dir " + q(tmp) + L" --no-record",
                    env)) {
        delete p;
        return false;
    }
    g_child = p->process;
    g_done = g_total = 0;
    g_prog_text.clear();
    g_prog_error.clear();
    g_cancelled = false;
    g_scenery_run = what;
    g_mode = kPreparing;
    CloseHandle(CreateThread(nullptr, 0, watch_scenery, p, 0, nullptr));
    InvalidateRect(g_win, nullptr, FALSE);
    return true;
}
static bool start_scenery() { return start_making(1); }
static void films_ended(DWORD code) {
    g_scenery_run = 0;
    remove_tree(scenery_tmp());
    films_made(true);
    if (code == 0) {   // (they are there to be seen)
        write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "films_all", "films_all = done"));
        g_set.film_hd = true;
        save_settings();
    }
    if (g_scenery_test >= 0) { g_scenery_test = static_cast<int>(code); return; }
    if (g_cancelled || code == 0) return;
    MessageBoxW(g_win, code == 4 ? T(L"Stopped: less than 2 GB are free on the disk. What was made stays.", L"Parou: há menos de 2 GB livres no disco. O que foi feito fica.")
                     : code == 3 ? T(L"The disc image could not be read to the end. What was made stays.", L"Não foi possível ler a imagem do disco até ao fim. O que foi feito fica.")
                     : code == 6 ? T(L"This graphics card cannot make the films.", L"Esta placa gr\u00e1fica n\u00e3o consegue fazer os filmes.")
                     : code == 8 ? T(L"This Windows could not write the films. The N editions of Windows need Microsoft's Media Feature Pack for that. What was made stays.", L"Este Windows n\u00e3o conseguiu gravar os filmes. As edi\u00e7\u00f5es N do Windows precisam do Media Feature Pack da Microsoft. O que foi feito fica.")
                                 : T(L"It did not finish. The log is in recompdata\\savefiles\\logs\\hd_films.log.", L"N\u00e3o terminou. O registo est\u00e1 em recompdata\\savefiles\\logs\\hd_films.log."),
                L"FFX Recomp", MB_ICONWARNING);
}
static void delete_films() {   // only the files made here (their names)
    WIN32_FIND_DATAW fd;
    const std::wstring dir = films_dir() + L"\\";
    const HANDLE h = FindFirstFileW((dir + L"*-*.*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = fd.cFileName;
            bool ours = n.size() >= 24 && n[16] == L'-';
            for (size_t k = 0; ours && k < 20; ++k) ours = k == 16 || (n[k] >= L'0' && n[k] <= L'9') || (k < 16 && n[k] >= L'a' && n[k] <= L'f');
            const std::wstring rest = ours ? n.substr(20) : std::wstring();
            if (rest == L".mp4" || rest == L".txt" || rest == L".part.mp4" || rest == L".part.txt") DeleteFileW((dir + n).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "films_all", "films_all = none"));
    films_made(true);
}
static void scenery_ended(DWORD code) {
    g_scenery_run = 0;
    remove_tree(scenery_tmp());
    scenery_made(true);
    std::string l = read_text(launcher_ini());
    if (code == 0) {
        std::string v;
        const std::string kind = std::to_string(scenery_kind()) + "x";
        if (!ini_get(l, "scenery_all", v)) v.clear();
        if (v.find(kind) == std::string::npos) l = ini_set(l, "scenery_all", "scenery_all = " + (v.empty() ? kind : v + " " + kind));
    } else if (code == 5) l = ini_set(l, "scenery_fast", "scenery_fast = " + scenery_mark());
    write_text(launcher_ini(), l);
    if (code == 5) g_focus = 0;   // (its row goes away)
    if (g_scenery_test >= 0) { g_scenery_test = static_cast<int>(code); return; }
    if (g_cancelled || code == 0) return;
    MessageBoxW(g_win, code == 5 ? T(L"Not needed on this PC: its graphics card makes each background as the room appears.", L"Não é preciso neste PC: a placa gráfica faz cada cenário no momento em que a sala aparece.")
                     : code == 4 ? T(L"Stopped: less than 2 GB are free on the disk. What was made stays.", L"Parou: há menos de 2 GB livres no disco. O que foi feito fica.")
                     : code == 3 ? T(L"The disc image could not be read to the end. What was made stays.", L"Não foi possível ler a imagem do disco até ao fim. O que foi feito fica.")
                                 : T(L"It did not finish. The log is in recompdata\\savefiles\\logs\\hd_scenery.log.", L"Não terminou. O registo está em recompdata\\savefiles\\logs\\hd_scenery.log."),
                L"FFX Recomp", code == 5 ? MB_ICONINFORMATION : MB_ICONWARNING);
}
static void delete_scenery() {   // only the pictures made here (their names), nothing else that may be in the folder
    WIN32_FIND_DATAW fd;
    const std::wstring dir = scenery_dir() + L"\\";
    const HANDLE h = FindFirstFileW((dir + L"*-*-r*-*x.dds").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            unsigned long long a, b;
            unsigned w, t, bits, k;
            if (std::swscanf(fd.cFileName, L"%llx-%llx-r%ux%u-%8x-%ux.dds", &a, &b, &w, &t, &bits, &k) == 6 && (k == 2 || k == 4)) DeleteFileW((dir + fd.cFileName).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "scenery_all", "scenery_all = none"));
    scenery_made(true);
}
static void card_answer(int k) {   // the question before Play: 0 play on the chosen card, 1 Auto (the dedicated card) and play, 2 back
    g_card_ask = false;
    g_hover = -1;
    if (g_moved.why >= 0) {   // the preset the launcher changed: 1 the one before (by its number: it stays there), else it is fine
        if (k == 1 && g_moved.why == 5) {
            try_60_again(), g_set.fps60 = true;
            keep_60(true);
        } else if (k == 1 && g_moved.why != 6) take_preset(g_moved.from), g_set.res = kPresets[g_moved.from].scale + 1;
        g_moved = {};
        save_settings();
        if (g_win) InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (g_ask_all) {   // all the HD scenery, or the films: 0 make it, 1 delete what is made, 2 back
        const int what = g_ask_all;
        g_ask_all = 0;
        if (k == 0 && (what == 2 || scenery_kind())) {
            if (!program_built()) MessageBoxW(g_win, T(L"The game has to be prepared first: press Play once.", L"Primeiro é preciso preparar o jogo: carrega uma vez em Jogar."), L"FFX Recomp", MB_ICONINFORMATION);
            else start_making(what);
        } else if (k == 1 && what == 2 && films_made().count) delete_films();
        else if (k == 1 && what == 1 && scenery_made().count) delete_scenery();
        if (g_win) InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (g_ask60 >= 0) {   // 60 FPS: 0 at a lower resolution, 1 anyway, 2 no
        if (k == 0) g_set.res = std::max(g_ask60, 1);   // (kScales is 1, 2, 3, 4: the choice of a resolution is its number)
        if (k == 0 || k == 1) try_60_again(), g_set.fps60 = true, g_set.hz60 = false, save_settings();
        g_ask60 = -1;
        if (g_win) InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (k == 1) { g_set.gpu = 0; save_settings(); }
    if (g_win) InvalidateRect(g_win, nullptr, FALSE);
    if (k == 0 || k == 1) launch();
}

static bool g_play_after = false;   // the preparation was started by Play: the game starts when it ends

static void open_list(int row) {
    const std::vector<Row> r = rows();
    if (row < 0 || row >= static_cast<int>(r.size())) return;
    if (!lists(r[static_cast<size_t>(row)])) { step(row, 1); return; }
    int current = -1;
    choices(r[static_cast<size_t>(row)], current);
    g_open = row;
    g_pick = std::max(current, 0);
    InvalidateRect(g_win, nullptr, FALSE);
}
static void choose(int k) {
    const std::vector<Row> r = rows();
    const int row = g_open;
    g_open = -1;
    if (row < 0 || row >= static_cast<int>(r.size())) return;
    const Row &w = r[static_cast<size_t>(row)];
    if (w.cheats) {   // a check box: on or off, and the list stays open for the next one
        if (k >= 0 && k < kCheatCount) g_set.cheats ^= 1 << k;
        g_open = row;
        g_pick = k;
        save_settings();
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (w.texts) choose_text(k);
    else if (w.voices_iso) choose_voices(k);
    else if (w.iso) {
        if (k == 0) choose_iso(g_win);
        else if (!g_disc.empty()) { g_iso.clear(); save_iso(); bring_disc(); }
    } else if (w.steam == 3) {
        if (k == 0) choose_steam_folder();
        else keep_steam_folder({});
    } else if (w.folder) {
        if (k == 0) choose_textures();
        else g_textures.clear();
    } else if (w.preset) {
        apply_preset(k);   // (Custom: nothing changes)
    } else if (w.rate) {
        set_rate(k);
    } else if (k >= 0 && k < static_cast<int>(w.values.size())) {
        if (w.value) *w.value = k;
        else set_look_index(k);
        if (w.value == &g_set.letters) g_set.letters_auto = false;
        if (w.value == &g_set.voices) voices_changed();
    }
    save_settings();
    InvalidateRect(g_win, nullptr, FALSE);
}

static void on_command(int id) {
    if (g_card_ask) {   // the question before Play: only its buttons (a click beside it = back)
        if (id >= 3200 && id <= 3202) card_answer(id - 3200);
        else if (id == 3299) card_answer(2);
        return;
    }
    if (id >= 3000 && id < 3100) {   // the language list: a language, or a click outside it
        if (id < 3000 + kLangCount) { set_lang(id - 3000); save_language(); }
        g_lang_open = false;
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (id == 1999) { g_open = -1; InvalidateRect(g_win, nullptr, FALSE); return; }
    if (id >= 2000) { choose(id - 2000); return; }
    if (id != 901) g_confirm_compile = false;
    if (id != 1101) g_confirm_keys = false;
    if (id >= 1000 && id < 1100) { g_capture = id - 1000; InvalidateRect(g_win, nullptr, FALSE); return; }
    if (id >= 1200 && id < 1200 + kTabCount) { g_tab = id - 1200; if (g_tab == 7) read_mods(); g_focus = 0; g_open = -1; InvalidateRect(g_win, nullptr, FALSE); return; }
    if (id == 1100) { g_mode = kSettings; g_capture = -1; InvalidateRect(g_win, nullptr, FALSE); return; }
    if (id == 1101) {
        if (!g_confirm_keys) { g_confirm_keys = true; InvalidateRect(g_win, nullptr, FALSE); return; }
        g_confirm_keys = false;
        restore_keys();
        InvalidateRect(g_win, nullptr, FALSE);
        return;
    }
    if (id == 900) {
        if (!fully_built() && !(g_skip_compile && program_built())) {
            if (start_prepare()) g_play_after = true;
            return;
        }
        play();
    } else if (id == 901) {
        if (g_skip_compile && !fully_built()) {
            // "Compile now": goes on from where it stopped (what is compiled stays)
            g_skip_compile = false;
            save_skip();
            g_play_after = false;
            start_prepare();
            return;
        }
        if (!g_confirm_compile) { g_confirm_compile = true; InvalidateRect(g_win, nullptr, FALSE); return; }
        g_confirm_compile = false;
        // the build and everything compiled so far go: the game is built again from the disc
        remove_tree(build_dir());
        remove_tree(cache_dir() + L"\\ee-live");
        remove_tree(cache_dir() + L"\\vu1-live");
        g_skip_compile = false;
        save_skip();
        g_play_after = false;
        start_prepare();
    } else if (id == 902) {
        DeleteFileW((saves_dir() + L"\\auto_resolution.txt").c_str()), try_60_again(), keep_60(false);   // (Auto forgets what it learnt, as with Default settings in the quick menu)
        const bool ja = g_set.ja_text;   // (the disc in use stays)
        g_set = default_settings();
        g_set.ja_text = ja;
        save_settings();
        InvalidateRect(g_win, nullptr, FALSE);
    } else if (id == 907) {   // this tab's settings back to the default
        for (const Row &w : rows()) reset_row(w);
        save_settings();
        InvalidateRect(g_win, nullptr, FALSE);
    } else if (id == 908) {
        check_updates();
    } else if (id == 909) {
        ShellExecuteW(nullptr, L"open", (std::wstring(L"https://github.com/") + kRepo + L"/releases/latest").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (id == 904) {   // the language list opens (or closes)
        g_lang_open = !g_lang_open;
        g_open = -1;
        InvalidateRect(g_win, nullptr, FALSE);
    } else if (id == 903) {
        g_cancelled = true;
        if (g_child) TerminateProcess(g_child, 1);
    } else if (id == 906) {
        g_skip_compile = true;
        save_skip();
        g_skip_now = true;
        g_cancelled = true;
        if (g_child) TerminateProcess(g_child, 1);
    } else if (id >= 100 && id < 900) {
        const int row = (id - 100) / 4, part = (id - 100) % 4;
        g_focus = row;
        if (part == 2) open_list(row);
        else step(row, part == 0 ? -1 : 1);
    }
}

// The mouse went from one place to another (ids of g_hits, -1: none): the parts of the window that look different for it
static std::vector<RECT> parts_of(int was, int id) {
    std::vector<RECT> r;
    const auto add = [&](RECT a, int x, int y, int wide = 0) {   // x, y: how much more around it; wide: its text is longer than the place to click
        if (wide) a.right = std::max(a.right, a.left + static_cast<LONG>(S(static_cast<float>(wide))));
        r.push_back({std::max(0L, a.left - x), std::max(0L, a.top - y), std::min(static_cast<LONG>(g_back.w), a.right + x), std::min(static_cast<LONG>(g_back.h), a.bottom + y)});
    };
    const auto row = [](int i) { return i >= 100 && i < 900 ? (i - 100) / 4 : -1; };
    for (const Hit &h : g_hits) {
        const bool list = h.id >= 2000 && h.id < 3000, asked = h.id >= 3200 && h.id <= 3202;
        if (list || asked) { add(h.r, 3, 3); continue; }   // (an open list or a question: where the mouse is not, the keyboard's choice is lit)
        if (h.id == 1999 || h.id == 3099 || h.id == 3299) continue;   // (all of the window, around those)
        if (row(h.id) >= 0 ? row(h.id) == row(was) || row(h.id) == row(id) : h.id == was || h.id == id)
            add(h.r, 3, row(h.id) >= 0 ? S(10) : 3, h.id == 902 || h.id == 907 ? 250 : h.id == 1101 ? 330 : 0);
    }
    const auto lit = [&](int i) { return row(i) >= 0 ? row(i) : g_focus; };
    if (g_mode == kSettings && lit(was) != lit(id)) add(g_box, 0, 0);   // what the setting does
    r.erase(std::remove_if(r.begin(), r.end(), [](const RECT &a) { return a.right <= a.left || a.bottom <= a.top; }), r.end());
    return r;
}
static void mouse_over(HWND w, int id) {
    if (id == g_hover) return;
    const std::vector<RECT> parts = parts_of(g_hover, id);
    g_hover = id;
    for (const RECT &r : parts) InvalidateRect(w, &r, FALSE);
    UpdateWindow(w);   // (at once, not when the mouse rests)
}
static std::vector<RECT> parts_to_draw(HWND w) {   // what Windows wants drawn again
    std::vector<RECT> r;
    const HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (GetUpdateRgn(w, region, FALSE) > NULLREGION) {
        std::vector<unsigned char> data(GetRegionData(region, 0, nullptr));
        if (!data.empty() && GetRegionData(region, static_cast<DWORD>(data.size()), reinterpret_cast<RGNDATA *>(data.data()))) {
            const auto *d = reinterpret_cast<const RGNDATA *>(data.data());
            const auto *a = reinterpret_cast<const RECT *>(d->Buffer);
            r.assign(a, a + d->rdh.nCount);
        }
    }
    DeleteObject(region);
    RECT all;
    GetClientRect(w, &all);
    if (r.size() > 40 || (r.size() == 1 && EqualRect(&r[0], &all))) r.clear();   // (all of it)
    return r;
}
static int hit(int x, int y) {
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
        if (x >= it->r.left && x < it->r.right && y >= it->r.top && y < it->r.bottom) {
            // a row's arrows win over the row
            if (it->id >= 100 && it->id < 900 && (it->id - 100) % 4 == 2) {
                for (const Hit &h : g_hits)
                    if (h.id / 4 == it->id / 4 && h.id != it->id && x >= h.r.left && x < h.r.right && y >= h.r.top && y < h.r.bottom) return h.id;
            }
            return it->id;
        }
    return -1;
}

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        const std::vector<RECT> parts = parts_to_draw(w);
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        paint(dc, parts);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER:   // once a second: the Picture tab's comparison shows the next choice (compare.inc)
#ifdef FFX_PAL
        {   // the copy of the voices goes on
            static bool was = false;
            static int seconds = 0;
            if (g_mode == kSettings && g_tab == 6 && ++seconds % 5 == 0) {
                const size_t had = have_discs().size();
                if (have_discs(true).size() != had) InvalidateRect(w, nullptr, FALSE);
            }
            const bool now = g_copying >= 0;
            if ((now || was) && g_mode == kSettings && g_tab == 6) InvalidateRect(w, nullptr, FALSE);
            was = now;
            if (const int why = now ? 0 : g_copy_failed.exchange(0)) MessageBoxW(w, why == 1 ? T(L"There is not enough free space on this drive for the voices (about 1.1 GB).", L"Não há espaço livre suficiente neste disco para as vozes (cerca de 1,1 GB).") : T(L"The voices could not be copied from that disc image.", L"Não foi possível copiar as vozes dessa imagem de disco."), L"FFX Recomp", MB_ICONWARNING);
        }
#endif
        if (static int beat = 0; g_mode == kSettings && g_tab == 7 && !g_card_ask && ++beat % (g_mods_heavy ? 15 : 3) == 0 && read_mods()) g_focus = std::min(g_focus, static_cast<int>(rows().size()) - 1), InvalidateRect(w, nullptr, FALSE);   // (a folder put there while the tab is open)
        if (wp == 7 && g_mode == kSettings && (g_tab == 1 || g_tab == 2 || g_tab == 5) && !g_card_ask) {
            compare::start();
            if (compare::tick()) InvalidateRect(w, g_open < 0 && !g_lang_open ? &g_box : nullptr, FALSE);
        }
        return 0;
    case WM_APP + 9: InvalidateRect(w, g_mode == kSettings && g_open < 0 && !g_lang_open && !g_card_ask ? &g_box : nullptr, FALSE); return 0;   // a comparison is ready
    case WM_MOUSEMOVE: {
        const int h = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        mouse_over(w, h);
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t);
        SetCursor(LoadCursorW(nullptr, h >= 0 && h != 1999 && h != 3299 ? IDC_HAND : IDC_ARROW));
        return 0;
    }
    case WM_MOUSELEAVE: mouse_over(w, -1); return 0;
    case WM_MOUSEWHEEL:
        if (g_mode == kSettings && g_tab == 7 && g_open < 0 && !g_card_ask && scroll_mods(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1)) InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, g_hover >= 0 && g_hover != 1999 && g_hover != 3299 ? IDC_HAND : IDC_ARROW)); return TRUE; }
        break;
    case WM_LBUTTONDOWN: {
        const int h = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h >= 0) on_command(h);
        return 0;
    }
    case WM_SYSKEYDOWN:   // Alt and F10 come this way
        if (g_mode != kControls || g_capture < 0) break;
        [[fallthrough]];
    case WM_KEYDOWN:
        if (g_mode == kControls) {
            if (g_capture >= 0) {
                if (wp == VK_ESCAPE) g_capture = -1;
                else if (const int sc = sdl_scancode(lp)) { assign_key(g_capture, sc); g_capture = -1; }
            } else if (wp == VK_ESCAPE || wp == VK_BACK) g_mode = kSettings;
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (g_mode != kSettings) return 0;
        if (g_card_ask) {   // the question before Play: up / down / Tab choose, Enter / space take, Esc goes back
            const auto there = [](int k) { return g_moved.why >= 0 ? k < (g_moved.why == 6 ? 1 : 2) : !g_ask_all || k == 2 || (g_ask_all == 2 ? k == 0 || films_made().count > 0 : scenery_kind() && (k == 0 || scenery_made().count > 0)); };
            if (wp == VK_UP) { do g_card_pick = (g_card_pick + 2) % 3; while (!there(g_card_pick)); }
            else if (wp == VK_DOWN || wp == VK_TAB) { do g_card_pick = (g_card_pick + 1) % 3; while (!there(g_card_pick)); }
            else if (wp == VK_RETURN || wp == VK_SPACE) { card_answer(there(g_card_pick) ? g_card_pick : 2); return 0; }
            else if (wp == VK_ESCAPE || wp == VK_BACK) { card_answer(2); return 0; }
            g_hover = -1;
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (g_lang_open) {   // the language list: up / down choose, Enter takes, Esc closes
            if (wp == VK_UP || wp == VK_DOWN) { set_lang(g_lang + (wp == VK_UP ? -1 : 1)); save_language(); }
            else if (wp == VK_RETURN || wp == VK_SPACE || wp == VK_ESCAPE || wp == VK_BACK) g_lang_open = false;
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (g_open >= 0) {   // an open list: up / down choose, Enter / space take, Esc closes
            int current = -1;
            const std::vector<Row> r = rows();
            const int n = g_open < static_cast<int>(r.size()) ? static_cast<int>(choices(r[static_cast<size_t>(g_open)], current).size()) : 0;
            if (wp == VK_UP && n) g_pick = (g_pick + n - 1) % n;
            else if (wp == VK_DOWN && n) g_pick = (g_pick + 1) % n;
            else if (wp == VK_RETURN || wp == VK_SPACE) { choose(g_pick); return 0; }
            else if (wp == VK_ESCAPE || wp == VK_BACK || wp == VK_LEFT || wp == VK_RIGHT) g_open = -1;
            g_hover = -1;
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_SPACE) { open_list(g_focus); return 0; }
        if (wp == VK_TAB || wp == VK_PRIOR || wp == VK_NEXT) {   // the next tab (Shift+Tab, Page Up: the one before)
            const bool back = wp == VK_PRIOR || (wp == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000));
            on_command(1200 + tab_beside(g_tab, back ? -1 : 1));
            return 0;
        }
        if (g_tab == 7 && ((wp == VK_UP && g_focus == 1 && scroll_mods(-1)) || (wp == VK_DOWN && g_focus == kModRows && scroll_mods(1)))) { InvalidateRect(w, nullptr, FALSE); return 0; }   // (more mods than the window has room for)
        if (wp == VK_UP) { g_focus = (g_focus + static_cast<int>(rows().size()) - 1) % static_cast<int>(rows().size()); InvalidateRect(w, nullptr, FALSE); }
        else if (wp == VK_DOWN) { g_focus = (g_focus + 1) % static_cast<int>(rows().size()); InvalidateRect(w, nullptr, FALSE); }
        else if (wp == VK_LEFT) step(g_focus, -1);
        else if (wp == VK_RIGHT) step(g_focus, 1);
        else if (wp == VK_RETURN) on_command(900);
        else if (wp == VK_ESCAPE) DestroyWindow(w);
        return 0;
    case WM_APP: {
        std::wstring *t = reinterpret_cast<std::wstring *>(lp);
        g_done = static_cast<unsigned>(wp), g_total = 1000;
        if (t) { g_prog_text = *t; delete t; }
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_APP + 2: {
        std::wstring *t = reinterpret_cast<std::wstring *>(lp);
        if (t) { g_prog_error = *t; delete t; }
        return 0;
    }
    case WM_APP + 7: {   // the look for a newer version ended (check_updates)
        std::wstring *t = reinterpret_cast<std::wstring *>(lp);
        const std::wstring tag = t ? *t : std::wstring();
        delete t;
        if (tag.empty()) g_update = kUpFailed;
        else {
            update_answer(tag);
            std::string l = read_text(launcher_ini());
            l = ini_set(l, "update_latest", "update_latest = " + to_utf8(tag));
            l = ini_set(l, "update_day", "update_day = " + std::to_string(today()));
            write_text(launcher_ini(), l);
        }
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_APP + 1: {   // the preparation ended
        ++g_files;
        if (g_scenery_run) {   // (or all the HD scenery)
            DWORD code = 1;
            if (g_child) { WaitForSingleObject(g_child, 10000); GetExitCodeProcess(g_child, &code); CloseHandle(g_child); g_child = nullptr; }
            g_mode = kSettings;
            InvalidateRect(w, nullptr, FALSE);
            g_scenery_run == 2 ? films_ended(code) : scenery_ended(code);
            return 0;
        }
        if (g_child) { WaitForSingleObject(g_child, 10000); CloseHandle(g_child); g_child = nullptr; }
        g_mode = kSettings;
        InvalidateRect(w, nullptr, FALSE);
        const bool done = fully_built() || (g_skip_compile && program_built());
        if (!done && !g_cancelled) {
            std::wstring t = program_built()
                ? T(L"Compiling the effects from the disc did not finish. The game still runs: what it needs is compiled while you play.",
                    L"A compilação dos efeitos do disco não terminou. O jogo funciona na mesma: o que for preciso é compilado durante o jogo.")
                : T(L"Building the game did not finish.", L"A compilação do jogo não terminou.");
            if (!g_prog_error.empty()) t += L"\n\n" + g_prog_error;
            t += T(L"\n\nThe log is in recompdata\\build\\build.log.", L"\n\nO registo está em recompdata\\build\\build.log.");
            MessageBoxW(w, t.c_str(), L"FFX Recomp", MB_ICONWARNING);
        }
        if (g_skip_now) { g_skip_now = false; g_play_after = false; if (program_built()) play(); return 0; }
        if (g_play_after) { g_play_after = false; if (!g_cancelled && (done || program_built())) play(); }
        return 0;
    }
    case WM_CLOSE:
        if (g_child) { g_cancelled = true; TerminateProcess(g_child, 1); }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        compare::stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

#ifdef LAUNCHER_TEST
int wmain(int argc, wchar_t **argv) {
    g_dir = argc > 1 ? argv[1] : folder_of_this();
    std::wstring others;
    const std::wstring disc = find_disc(others);
    std::wprintf(L"disc: [%ls]\nothers:%ls\n", disc.c_str(), others.c_str());
    return disc.empty() ? 1 : 0;
}
#else
// A path Recomp Launcher passes on Linux (Proton/Wine) is a Unix one ("/home/x/..."): Windows programs read it as a folder of the current
// drive, so the compiler could not write "/home/x/...\build\obj\table.o" (setup stopped with code 5). Wine's own name for it (Z:\home\x\...)
// works everywhere; outside Wine such a path does not come.
static std::wstring windows_path(std::wstring p) {
    if (p.size() < 2 || p[0] != L'/' || p[1] == L'/') return p;
    using DosName = LPWSTR(CDECL *)(LPCSTR);
    if (const auto dos = reinterpret_cast<DosName>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_dos_file_name"))) {
        if (LPWSTR w = dos(to_utf8(p).c_str())) {
            std::wstring r = w;
            HeapFree(GetProcessHeap(), 0, w);
            return r;
        }
    }
    for (wchar_t &c : p)
        if (c == L'/') c = L'\\';
    return L"Z:" + p;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_dir = folder_of_this();
    // the arguments Recomp Launcher passes (recomplauncher.json): --prepare / --play, --game=<disc> (or --game <disc>), --data <folder>
    bool do_prepare = false, do_play = false, program_only = false, this_disc = false;   // (this_disc: the window's own start of the build, with the disc chosen in it)
    std::wstring game_arg, data_arg, voices_arg;   // (voices_arg: --voices=<the first Japanese disc>, an extra of Recomp Launcher's setup)
    {
        int argc = 0;
        LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; argv && i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a == L"--prepare") do_prepare = true;
            else if (a == L"--play") do_play = true;
            else if (a == L"--program-only") program_only = true;
            else if (a == L"--this-disc") this_disc = true;
            else if (a.rfind(L"--game=", 0) == 0) game_arg = a.substr(7);
            else if (a == L"--game" && i + 1 < argc) game_arg = argv[++i];
            else if (a.rfind(L"--data=", 0) == 0) data_arg = a.substr(7);
            else if (a.rfind(L"--voices=", 0) == 0) voices_arg = a.substr(9);
            else if (a == L"--data" && i + 1 < argc) data_arg = argv[++i];
        }
        if (argv) LocalFree(argv);
    }
    if (data_arg.empty()) {
        wchar_t d[MAX_PATH * 4];
        const DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", d, static_cast<DWORD>(sizeof d / sizeof d[0]));
        if (n && n < sizeof d / sizeof d[0]) data_arg.assign(d, n);
    }
    data_arg = windows_path(data_arg);
    game_arg = windows_path(game_arg);
    voices_arg = windows_path(voices_arg);
    g_data = data_arg.empty() ? g_dir + L"\\recompdata" : data_arg;
    while (g_data.size() > 3 && (g_data.back() == L'\\' || g_data.back() == L'/')) g_data.pop_back();
    make_dirs(g_data);
    move_to_savefiles();
    load_language();
#ifdef FFX_PAL
    if (!voices_arg.empty() && exists(voices_arg)) {
        std::string raw;
        g_voices_iso = voices_arg, g_voices_new = !(ini_get_raw(read_text(launcher_ini()), "voices_given", raw) && from_utf8(raw) == voices_arg);
    }
#endif
    if (!exists(g_dir + L"\\sdk\\build_id")) {
        if (!do_prepare && !do_play)
            MessageBoxW(nullptr, (T(L"A file of the game is missing:\n\n", L"Falta um ficheiro do jogo:\n\n") + g_dir + L"\\sdk\\build_id\n\n" +
                              T(L"FFX Recomp.exe has to stay in the FFX Recomp folder, next to bin, sdk and compiler.",
                                L"O FFX Recomp.exe tem de ficar na pasta FFX Recomp, ao lado das pastas bin, sdk e compiler.")).c_str(),
                        L"FFX Recomp", MB_ICONERROR);
        return kBuildMissing;
    }
    if (do_prepare) {  // no window: Recomp Launcher's setup step, or the launcher window reading the lines
        g_out = GetStdHandle(STD_OUTPUT_HANDLE);
        std::wstring others;
        g_disc = find_disc(others);
        if (!game_arg.empty() && this_disc) g_iso = game_arg;
        else if (!game_arg.empty()) take_game(game_arg);
        else load_iso();
        if (g_disc.empty() && g_iso.empty()) { say("error no disc image (--game=<file>)"); return kBuildWrongDisc; }
        // On a Steam Deck RecompLauncher's setup makes the effects too: its game opens by itself there (Big Picture), so ours never asked, and they took the first half hour of play (28/12, a Deck's logs).
        // (Not from this launcher's own window, this_disc: there the player chose "Skip and play")
        const int code = build_game(disc_arg(), program_only, program_only && !this_disc && prepares_here() && prepares_first());   // (elsewhere the game's start screen does them, which has a button to play at once)
        if (g_build_log) std::fclose(g_build_log);
        std::string v;
        if (code == 0 && !ini_get(read_text(keys_path()), "hd_world", v)) {   // no settings yet, or from before 1.0.13: this PC's preset, written before the first start, so that Recomp Launcher's settings page shows it
            g_iso.clear(), load_iso();   // (launcher.ini's own, not --game's)
            load_settings(), save_settings();
        }
        return code;
    }
    // Recomp Launcher's Play opens this launcher, like a start from the folder: the HD texture folder and the choices that Recomp Launcher's
    // settings do not have are here, and its Play starts the game (the launcher waits for it, so Recomp Launcher sees the session end when
    // the game ends). In Recomp Launcher's Big Picture mode (controller only) the game starts at once, with the saved settings.
    std::wstring rl_mode;
    {
        wchar_t m[64];
        const DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER_MODE", m, 64);
        if (n && n < 64) rl_mode.assign(m, n);
    }
    if (do_play && rl_mode == L"bigpicture") {
        std::wstring others;
        g_disc = find_disc(others);
        if (!game_arg.empty()) take_game(game_arg);
        else load_iso();
        load_settings();
        bring_disc();
        if (!program_built()) return kBuildNotBuilt;
        if (g_moved.why >= 0) {   // (no window of ours here: the game says it)
            wchar_t note[300];
            const Card *used = used_card();
            if (g_moved.why == 5) std::swprintf(note, 300, T(L"60 FPS turned off: this PC did not keep up", L"60 FPS desligados: este PC não acompanhava"));
            else if (g_moved.why == 6) std::swprintf(note, 300, world_too_slow() ? T(L"HD 3D world turned off: your %ls is not fast enough for it", L"Mundo 3D em HD desligado: a tua %ls não é rápida que chegue") : T(L"HD 3D world off: on your %ls it comes in little by little", L"Mundo 3D em HD desligado: na tua %ls vai aparecendo aos poucos"), short_card(used ? used->name : L"").c_str());
            else std::swprintf(note, 300, T(L"Preset changed to %ls: it fits your %ls better", L"Predefinição mudada para %ls: serve melhor à tua %ls"), preset_label(g_moved.to), short_card(used ? used->name : L"").c_str());
            SetEnvironmentVariableW(L"PS2_START_NOTE", note);
        }
        if (pc_test::wanted() && pc_test::run()) return 0;
        const long code = run_game(false);
        return code < 0 ? kBuildNotBuilt : static_cast<int>(code);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::wstring others;
    g_disc = find_disc(others);
    if (!game_arg.empty()) take_game(game_arg);   // the copy Recomp Launcher passes (--play --game=...)
    else load_iso();
    if (g_disc.empty() && g_iso.empty()) {
        std::wstring ask = T(L"The disc of ", L"O disco de ") + std::wstring(kWrongDisc) + T(L" is not in:\n", L" não está em:\n") + g_dir + L"\\games\\ffx\n\n" +
                           T(L"Do you want to choose where its .iso image is?", L"Queres escolher onde está a imagem .iso?");
        if (!others.empty()) ask += T(L"\n\nImages found that are not that version:", L"\n\nImagens encontradas que não são essa versão:") + others;
        if (MessageBoxW(nullptr, ask.c_str(), L"FFX Recomp", MB_ICONQUESTION | MB_YESNO) == IDYES && choose_iso(nullptr)) others.clear();
    }
    if (g_disc.empty() && g_iso.empty()) {
        std::wstring t = T(L"The disc of ", L"O disco de ") + std::wstring(kWrongDisc) + T(L" is not in:\n", L" não está em:\n") + g_dir + L"\\games\\ffx\n\n" +
                         T(L"Put the game's .iso image there (any name). This program was made from that version: other versions do not work with it.",
                           L"Coloca aí a imagem .iso do jogo (com qualquer nome). Este programa foi feito a partir dessa versão e não funciona com outras.");
        if (!others.empty()) t += T(L"\n\nImages found that are not that version:", L"\n\nImagens encontradas que não são essa versão:") + others;
        MessageBoxW(nullptr, t.c_str(), L"FFX Recomp", MB_ICONERROR);
        return 1;
    }
    move_to_savefiles();
    load_settings();
    bring_disc();
#ifdef FFX_PAL
    DeleteFileW((voices_copy() + L".part").c_str());   // a copy of the voices the last run did not finish
#endif
    wchar_t said[MAX_PATH];
    if (GetEnvironmentVariableW(L"FFX_LAUNCHER_SAY", said, MAX_PATH)) {   // (tests) the preset of this PC, and the settings as they were read; then they are written
        const auto on = [](bool b) { return b ? "on" : "off"; };
        const std::string t = std::string("pc=") + kPresetNames[pc_preset()] + " auto=" + std::to_string(kScales[auto_scale()]) + "x preset=" + kPresetNames[shown_preset()] + " scale=" + (g_set.res ? std::to_string(kScales[g_set.res - 1]) : "auto") +
                              " aa=" + std::to_string(g_set.aa) + " look=" + std::to_string(g_set.look) + " text=" + std::to_string(g_set.text) + " hd=" + on(g_set.hd) + (g_set.hd_auto ? "(auto)" : "") + " world=" + on(g_set.world_hd) + " films=" + on(g_set.film_hd) + " letters=" + (!g_set.letters_auto && g_set.letters == 2 ? "slim" : on(g_set.letters_auto ? letters_by_hd() : g_set.letters != 0)) + (g_set.letters_auto ? "(auto)" : "") +
                              " distant=" + std::to_string(g_set.distant) + " detail=" + on(g_set.detail) + " deck=" + on(g_set.deck) + " fps60=" + on(g_set.fps60) + (g_moved.why >= 0 ? std::string(" MOVED from ") + kPresetNames[g_moved.from] + ", why " + std::to_string(g_moved.why) : "") + "\n";
        save_settings();
        write_text(said, t);
        return 0;
    }
    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&g_gdiplus, &gsi, nullptr);

    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"FFXRecompLauncher";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    const UINT dpi = GetDpiForSystem();
    g_scale = static_cast<float>(dpi) / 96.0f;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r{0, 0, S(kW), S(window_height())};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    g_win = CreateWindowExW(0, wc.lpszClassName, L"FFX Recomp", style, (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh,
                            nullptr, nullptr, inst, nullptr);
    if (!g_win) return 1;
    // dark title bar (Windows 10 20H1 and later)
    BOOL dark = TRUE;
    using DwmSet = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
        if (auto set = reinterpret_cast<DwmSet>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) set(g_win, 20, &dark, sizeof dark);
    wchar_t shot[MAX_PATH];
    if (GetEnvironmentVariableW(L"FFX_COMPARE_SHOT", shot, MAX_PATH)) {   // (tests) every comparison, made and drawn into <path>_<option>_<choice>.png
        g_tab = 1;
        compare::start();
        for (int i = 0; i < 6000 && compare::g_busy; ++i) Sleep(100);
        for (int lang = 0; lang < 2 * kLangCount; ++lang) {   // (the Picture tab, then the HD one)
            set_lang(lang % kLangCount), g_tab = lang < kLangCount ? 1 : 5;
            const std::vector<Row> pr = rows();
            for (size_t i = 0; i < pr.size(); ++i) {
                const int s = compare::set_of_row(pr[i]);
                if (s < 0) continue;
                g_focus = static_cast<int>(i);
                g_hover = -1;
                compare::g_shown = -1;
                save_shot(std::wstring(shot) + L"_" + from_utf8(lang_code(lang % kLangCount)) + L"_" + from_utf8(compare::set_of(s).name) + L"_0.png");
                for (size_t k = 1; lang % kLangCount == 1 && k < compare::set_of(s).shots.size(); ++k) {
                    compare::tick();
                    save_shot(std::wstring(shot) + L"_pt_" + from_utf8(compare::set_of(s).name) + L"_" + std::to_wstring(k) + L".png");
                }
            }
        }
        compare::stop();
        return 0;
    }
#ifdef FFX_PAL
    if (GetEnvironmentVariableW(L"FFX_VOICES_TEST", shot, MAX_PATH)) {   // (tests) the copy of the voices, from that image; and how it ended beside it
        const int r = copy_voices(shot, voices_copy());
        write_text(voices_copy() + L".txt", std::to_string(r) + (voices_whole() ? " whole" : " without the films"));
        return r;
    }
#endif
    if (GetEnvironmentVariableW(L"FFX_SCENERY_TEST", shot, MAX_PATH)) {   // (tests) all the HD scenery as if asked for: stopped once, gone on with, deleted; pictures of the window and what happened into <path>_*
        std::string told;
        const auto tell = [&](const char *what) {
            const SceneryMade &m = scenery_made(true);
            std::string all, fast;
            ini_get(read_text(launcher_ini()), "scenery_all", all), ini_get_raw(read_text(launcher_ini()), "scenery_fast", fast);
            told += std::string(what) + ": " + std::to_string(m.count) + " pictures " + std::to_string(m.kind) + "x, " + std::to_string(static_cast<int>(m.mb)) + " MB; scenery_all=" + all + " scenery_fast=" + fast + " row=" + to_utf8(scenery_not_needed() ? L"not needed" : scenery_all_made() ? L"all made" : L"make") + " tmp=" + (exists(scenery_tmp()) ? "there" : "gone") + "\n";
            write_text(std::wstring(shot) + L"_said.txt", told);
        };
        g_tab = 5, g_scenery_test = 0;
        tell("before");
        for (int round = 0; round < 2; ++round) {
            const ULONGLONG began = GetTickCount64();
            if (!start_scenery()) { told += "did not start\n"; break; }
            int n = 0;
            MSG msg;
            while (g_scenery_run && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_APP && n < 3 && GetTickCount64() - began > 5000u * (n + 1)) {
                    save_shot(std::wstring(shot) + L"_" + std::to_wstring(round) + L"_" + std::to_wstring(n++) + L".png");
                    told += "  " + std::to_string(GetTickCount64() - began) + " ms: " + std::to_string(g_done) + " " + to_utf8(g_prog_text) + "\n";
                }
                if (!round && n == 2 && !g_cancelled) on_command(903);   // Cancel
            }
            told += "  ended with " + std::to_string(g_scenery_test) + " after " + std::to_string(GetTickCount64() - began) + " ms\n";
            tell(round ? "gone on with" : "stopped");
        }
        delete_scenery();
        tell("deleted");
        return 0;
    }
    if (GetEnvironmentVariableW(L"FFX_LAUNCHER_CHECK", shot, MAX_PATH)) {   // (tests) every way of the mouse, drawn in parts, against the whole window drawn; and what each took
        std::string told;
        HDC screen = GetDC(nullptr);
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        const auto now = [&] { LARGE_INTEGER l; QueryPerformanceCounter(&l); return 1000.0 * static_cast<double>(l.QuadPart) / static_cast<double>(f.QuadPart); };
        const auto look = [&](HDC dc, HBITMAP b, int W, int H) {
            std::vector<unsigned> px(static_cast<size_t>(W) * static_cast<size_t>(H));
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof bi.bmiHeader, bi.bmiHeader.biWidth = W, bi.bmiHeader.biHeight = -H, bi.bmiHeader.biPlanes = 1, bi.bmiHeader.biBitCount = 32;
            GdiFlush();
            GetDIBits(dc, b, 0, static_cast<UINT>(H), px.data(), &bi, DIB_RGB_COLORS);
            for (unsigned &p : px) p &= 0xFFFFFF;
            return px;
        };
        unsigned seed = 1;
        long long tried = 0, wrong = 0;
        for (const float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            g_scale = scale;
            SetWindowPos(g_win, nullptr, 0, 0, S(kW) + 60, S(window_height()) + 90, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            RECT rc;
            GetClientRect(g_win, &rc);
            HDC a = CreateCompatibleDC(screen), b = CreateCompatibleDC(screen);
            HBITMAP ba = CreateCompatibleBitmap(screen, rc.right, rc.bottom), bb = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
            SelectObject(a, ba), SelectObject(b, bb);
            double part = 0, whole = 0, worst = 0;
            long long n = 0;
            for (int lang = 0; lang < (scale == 1.0f ? kLangCount : 2); ++lang)
                for (int state = 0; state < kTabCount + 5; ++state) {
                    set_lang(lang), g_mode = kSettings, g_open = -1, g_lang_open = g_card_ask = false, g_ask_all = 0, g_ask60 = -1, g_hover = -1, g_focus = 0, g_pick = 0, g_tab = std::min(state, kTabCount - 1);
                    if (state == kTabCount) g_tab = 1, g_open = 0;
                    else if (state == kTabCount + 1) g_tab = 0, g_open = static_cast<int>(rows().size()) - 1;
                    else if (state == kTabCount + 2) g_lang_open = true;
                    else if (state == kTabCount + 3) g_tab = 1, g_card_ask = true, g_card_pick = 1, g_card_weak = L"Radeon(TM) Graphics", g_card_strong = L"RTX 4090";
                    else if (state == kTabCount + 4) g_mode = kControls;
                    paint(a);
                    for (int turn = 0; turn < 60; ++turn) {
                        const size_t k = (seed = seed * 1103515245u + 12345u) / 65536u % (g_hits.size() + 1);
                        const int id = k < g_hits.size() ? g_hits[k].id : -1;
                        if (id == g_hover) continue;
                        const std::vector<RECT> parts = parts_of(g_hover, id);
                        const double t0 = now();
                        g_hover = id;
                        if (!parts.empty()) paint(a, parts);
                        const double t1 = now();
                        paint(b);
                        const double t2 = now();
                        part += t1 - t0, whole += t2 - t1, worst = std::max(worst, t1 - t0), ++n, ++tried;
                        const auto pa = look(a, ba, rc.right, rc.bottom), pb = look(b, bb, rc.right, rc.bottom);
                        if (pa == pb) continue;
                        ++wrong;
                        size_t d = pa.size(), many = 0;
                        int most = 0;
                        for (size_t q = 0; q < pa.size(); ++q) {
                            if (pa[q] == pb[q]) continue;
                            d = std::min(d, q), ++many;
                            for (int c = 0; c < 24; c += 8) most = std::max(most, std::abs(static_cast<int>(pa[q] >> c & 255) - static_cast<int>(pb[q] >> c & 255)));
                        }
                        if (wrong < 40) told += "scale " + std::to_string(scale) + " language " + std::to_string(lang) + " state " + std::to_string(state) + " turn " + std::to_string(turn) + " to " + std::to_string(id) + ": " + std::to_string(many) + " pixels, at most " + std::to_string(most) + " of 255, first at " + std::to_string(d % static_cast<size_t>(rc.right)) + " " + std::to_string(d / static_cast<size_t>(rc.right)) + "\n";
                        BitBlt(a, 0, 0, rc.right, rc.bottom, b, 0, 0, SRCCOPY);
                    }
                }
            char line[200];
            std::snprintf(line, 200, "%.2f (%ld x %ld): %lld moves, %.2f ms each, worst %.2f; the whole window %.2f ms\n", static_cast<double>(scale), rc.right, rc.bottom, n, part / static_cast<double>(n), worst, whole / static_cast<double>(n));
            told += line;
        }
        told += std::to_string(tried) + " moves, " + std::to_string(wrong) + " different from the whole window drawn\n";
        write_text(shot, told);
        return wrong ? 1 : 0;
    }
    if (GetEnvironmentVariableW(L"FFX_LAUNCHER_SHOT", shot, MAX_PATH)) {
        wchar_t ut[64];
        if (GetEnvironmentVariableW(L"FFX_UPDATE_TEST", ut, 64)) check_updates();   // (no network in the shots)
        if (g_moved.why >= 0) {   // the launcher as it opens after a preset changed by itself
            g_tab = 1, g_card_ask = true, g_card_pick = 0;
            for (int l = 0; l < kLangCount; ++l) set_lang(l), save_shot(std::wstring(shot) + L"_opened_" + from_utf8(lang_code(l)) + L".png");
            g_tab = 0, g_card_ask = false, g_moved = {};
        }
        set_lang(0);
        save_shot(std::wstring(shot) + L"_settings_en.png");
        set_lang(1);
        save_shot(std::wstring(shot) + L"_settings_pt.png");
        for (int l = 2; l < kLangCount; ++l) {   // French, Spanish, German, Italian: the Picture tab with the Resolution in focus
            set_lang(l);
            g_tab = 1;
            const std::vector<Row> pr = rows();
            for (size_t i = 0; i < pr.size(); ++i)
                if (pr[i].value == &g_set.res) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_tab1_" + from_utf8(lang_code(l)) + L".png");
            g_tab = 5, g_focus = 0;
            save_shot(std::wstring(shot) + L"_tab5_" + from_utf8(lang_code(l)) + L".png");
            for (const int t : {2, 3, 4, 6, 7}) {
                g_tab = t, g_focus = 0;
                save_shot(std::wstring(shot) + L"_tab" + std::to_wstring(t) + L"_" + from_utf8(lang_code(l)) + L".png");
            }
            g_tab = 0;
        }
        set_lang(1);
        g_lang_open = true;   // the language list open
        save_shot(std::wstring(shot) + L"_lang_pt.png");
        g_lang_open = false;
        for (int t = 1; t < kTabCount; ++t) {   // the other tabs, in Portuguese and in English
            g_tab = t;
            save_shot(std::wstring(shot) + L"_tab" + std::to_wstring(t) + L"_pt.png");
            set_lang(0);
            save_shot(std::wstring(shot) + L"_tab" + std::to_wstring(t) + L"_en.png");
            set_lang(1);
        }
        for (int l = 0; l < 2; ++l) {   // the question before 60 FPS: a card inside the processor at 2x (its time as measured here: a battle, 28.8 ms)
            set_lang(l), g_tab = 2;
            g_card_weak = L"Radeon(TM) Graphics", g_ask60 = 1, g_ask60_now = 2, g_ask60_ms = 28.8, g_card_ask = true, g_card_pick = 0, g_hover = -1;
            save_shot(std::wstring(shot) + (l ? L"_ask60_pt.png" : L"_ask60_en.png"));
            g_card_ask = false, g_ask60 = -1;
        }
        for (int l = 0; l < kLangCount; ++l) {   // the question about all the HD scenery, and its row in focus
            set_lang(l), g_tab = 5;
            const std::vector<Row> fr = rows();
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].scenery) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_scenery_" + from_utf8(lang_code(l)) + L".png");
            g_ask_all = 1, g_card_ask = true, g_card_pick = 0, g_hover = -1;
            save_shot(std::wstring(shot) + L"_sceneryask_" + from_utf8(lang_code(l)) + L".png");
            g_ask_all = 0, g_card_ask = false, g_focus = 0;
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].films) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_films_" + from_utf8(lang_code(l)) + L".png");
            g_ask_all = 2, g_card_ask = true, g_card_pick = 0, g_hover = -1;
            save_shot(std::wstring(shot) + L"_filmsask_" + from_utf8(lang_code(l)) + L".png");
            g_ask_all = 0, g_card_ask = false, g_tab = 3;
            const std::vector<Row> cr = rows();
            for (size_t i = 0; i < cr.size(); ++i)
                if (cr[i].value == &g_set.icons) g_focus = static_cast<int>(i);
            const int icons_kept = g_set.icons;
            g_set.icons = 4;
            save_shot(std::wstring(shot) + L"_icons_" + from_utf8(lang_code(l)) + L".png");
            g_set.icons = icons_kept, g_tab = 1, g_focus = 0;
        }
        for (int l = 0; l < kLangCount; ++l) {   // the Game tab with Skip films in focus, in every language
            set_lang(l), g_tab = 0;
            const std::vector<Row> fr = rows();
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].toggle == &g_set.film_skip) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_tab0_" + from_utf8(lang_code(l)) + L".png");
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].toggle == &g_set.no_battles) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_r3_" + from_utf8(lang_code(l)) + L".png");
            for (int k = 1; k <= 4; ++k) {   // and the Steam version's saves
                for (size_t i = 0; i < fr.size(); ++i)
                    if (fr[i].steam == k) g_focus = static_cast<int>(i);
                save_shot(std::wstring(shot) + (k == 1 ? L"_steamin_" : k == 2 ? L"_steamout_" : k == 3 ? L"_steamfolder_" : L"_steamboth_") + from_utf8(lang_code(l)) + L".png");
            }
        }
        for (int l = 0; l < kLangCount; ++l) {   // 60 Hz chosen (its warning), the list open, in every language
            const bool f = g_set.fps60, h = g_set.hz60;
            set_lang(l), g_tab = 2, g_focus = 0, g_set.fps60 = false, g_set.hz60 = true;
            save_shot(std::wstring(shot) + L"_60hz_" + from_utf8(lang_code(l)) + L".png");
            g_open = 0, g_pick = 2;
            save_shot(std::wstring(shot) + L"_rates_" + from_utf8(lang_code(l)) + L".png");
            g_open = -1, g_set.fps60 = f, g_set.hz60 = h;
        }
        set_lang(0);
        for (int t = 0; t < kTabCount; ++t) {   // every list open: each has to fit in the window
            g_tab = t;
            const std::vector<Row> lr = rows();
            for (size_t i = 0; i < lr.size(); ++i)
                if (lists(lr[i])) {
                    int current = -1;
                    choices(lr[i], current);
                    g_open = g_focus = static_cast<int>(i), g_pick = std::max(current, 0);
                    save_shot(std::wstring(shot) + L"_list_" + std::to_wstring(t) + L"_" + std::to_wstring(i) + L".png");
                }
            g_open = -1, g_focus = 0;
        }
        for (int l = 0; l < kLangCount; ++l) {   // the HD 3D world row in focus
            set_lang(l), g_tab = 5;
            const std::vector<Row> fr = rows();
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].toggle == &g_set.world_hd) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_world_" + from_utf8(lang_code(l)) + L".png");
        }
        for (int l = 0; l < 2; ++l) {   // the HD films row in focus
            set_lang(l), g_tab = 5;
            const std::vector<Row> fr = rows();
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].toggle == &g_set.film_hd) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + (l ? L"_filmhd_pt.png" : L"_filmhd_en.png"));
        }
        for (int l = 0; l < 2; ++l) {   // the 60 FPS row in focus
            set_lang(l), g_tab = 2;
            const std::vector<Row> fr = rows();
            for (size_t i = 0; i < fr.size(); ++i)
                if (fr[i].rate) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + (l ? L"_60fps_pt.png" : L"_60fps_en.png"));
        }
        {   // the Advanced tab with the Graphics card row in focus (21/12)
            set_lang(1);
            g_tab = 4;
            const std::vector<Row> ar = rows();
            for (size_t i = 0; i < ar.size(); ++i)
                if (ar[i].value == &g_set.gpu) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_gpu_pt.png");
            set_lang(0);
            save_shot(std::wstring(shot) + L"_gpu_en.png");
            set_lang(1);
        }
        {   // the question before Play (a card inside the processor chosen by hand, 23/12), in every language, and the mouse on the first
            g_card_ask = true, g_card_pick = 1, g_hover = -1;
            g_card_weak = L"Radeon(TM) Graphics", g_card_strong = L"RTX 4090";
            for (int l = 0; l < kLangCount; ++l) {
                set_lang(l);
                save_shot(std::wstring(shot) + L"_cardask_" + from_utf8(lang_code(l)) + L".png");
            }
            set_lang(1);
            g_hover = 3200;
            save_shot(std::wstring(shot) + L"_cardask_mouse_pt.png");
            g_hover = -1, g_card_ask = false;
        }
        g_tab = 1, g_card_ask = true, g_card_pick = 0, g_hover = -1;
        for (int l = 0; l < kLangCount; ++l) {   // the preset that changed by itself: said when the launcher opens
            set_lang(l);
            for (const Moved &m : {Moved{2, 1, 1}, Moved{2, 1, 2}, Moved{2, 1, 3}, Moved{1, 2, 4}, Moved{2, 2, 5}, Moved{2, 2, 6}}) {
                g_moved = m;
                save_shot(std::wstring(shot) + L"_moved" + std::to_wstring(m.why) + L"_" + from_utf8(lang_code(l)) + L".png");
            }
        }
        g_moved = {}, g_card_ask = false;
        set_lang(1);
        {   // the Picture tab with the Resolution row in focus: its cost and the advice for the card (gpu_profile.txt)
            g_tab = 1;
            const std::vector<Row> pr = rows();
            for (size_t i = 0; i < pr.size(); ++i)
                if (pr[i].value == &g_set.res) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_resolution_pt.png");
            set_lang(0);
            save_shot(std::wstring(shot) + L"_resolution_en.png");
            set_lang(1);
            {   // the same with the integrated graphics chosen by hand: the VRAM box and the advice are that card's (24/12)
                const int chosen = g_set.gpu;
                for (size_t i = 0; i < cards().size(); ++i)
                    if (cards()[i].inside) g_set.gpu = static_cast<int>(i) + 1;
                save_shot(std::wstring(shot) + L"_resolution_integrated_pt.png");
                set_lang(0);
                save_shot(std::wstring(shot) + L"_resolution_integrated_en.png");
                set_lang(1);
                g_set.gpu = chosen;
            }
            g_focus = 0;
            g_open = 0;   // the Preset list open
            int current = 0;
            choices(rows()[0], current);
            g_pick = std::max(current, 0);
            save_shot(std::wstring(shot) + L"_preset_pt.png");
            g_open = -1;
            const Settings keep = g_set;   // two settings changed: the dots and "Reset this tab (2)"
            g_set.aa = 0;
            g_set.fps = true;
            save_shot(std::wstring(shot) + L"_changed_pt.png");
            set_lang(0);
            save_shot(std::wstring(shot) + L"_changed_en.png");
            set_lang(1);
            g_set = keep;
        }
        g_tab = 0;
        {   // the cheats list open, two of them on
            const int keep = g_set.cheats;
            g_set.cheats = 0x5;
            g_open = static_cast<int>(rows().size()) - 1;
            g_pick = 0;
            save_shot(std::wstring(shot) + L"_cheats_pt.png");
            set_lang(0);
            save_shot(std::wstring(shot) + L"_cheats_en.png");
            set_lang(1);
            g_open = -1;
            g_set.cheats = keep;
        }
        g_mode = kPreparing, g_done = 123, g_total = 526;
        save_shot(std::wstring(shot) + L"_progress_pt.png");
        set_lang(0);
        save_shot(std::wstring(shot) + L"_progress_en.png");
        set_lang(1);
        g_scenery_run = 2, g_done = 238, g_total = 1000, g_prog_text = L"Filme 12 de 49  \u00b7  faltam cerca de 19 minutos";
        save_shot(std::wstring(shot) + L"_filmsrun_pt.png");
        g_scenery_run = 1, g_done = 412, g_total = 1000, g_prog_text = L"Imagem 1289 de 3119  \u00b7  faltam cerca de 4 minutos";
        save_shot(std::wstring(shot) + L"_sceneryrun_pt.png");
        gp::GdiplusShutdown(g_gdiplus);
        return 0;
    }
    if (g_moved.why >= 0) g_tab = 1, g_card_ask = true, g_card_pick = 0;   // (the preset goes with the PC, and it changed: said once)
    SetTimer(g_win, 7, 1000, nullptr);   // the Picture tab's comparisons (WM_TIMER)
    ShowWindow(g_win, show == SW_HIDE ? SW_SHOWNORMAL : show);
    UpdateWindow(g_win);
    update_at_start();
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_child) { TerminateProcess(g_child, 1); CloseHandle(g_child); }
    gp::GdiplusShutdown(g_gdiplus);
    return 0;
}
#endif
