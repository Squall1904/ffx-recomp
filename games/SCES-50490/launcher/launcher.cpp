// FFX Recomp launcher: a window with the settings of the quick menu (F1), Play and Compile again. The release carries no game code: before
// the first Play (and after an update, or on Compile again) it builds the game for this PC from the player's disc (build_game.inc: the
// translator, the compiler in compiler\, then the programs the game loads from the disc compiled beforehand), showing the progress, and
// then starts recompdata\build\ps2run.exe with no console window. Everything it and the game write is in recompdata (Recomp Launcher's
// {data}): savefiles (memory card, keys.ini, save states, logs), launcher.ini, build, cache.
// Recomp Launcher: "--prepare --game=<disc> --data <folder>" builds with no window ("progress" lines on stdout), "--play --game=<disc>
// --data <folder>" starts the game at once with the saved settings (no window of its own) and returns the game's exit code.
// Built with llvm-mingw: clang++ -O2 -municode -mwindows -static launcher.cpp launcher_res.o -lgdiplus -o "FFX Recomp.exe"
// -DFFX_PAL builds the one for the European disc (SCES_504.90): it adds the 50 / 60 Hz choice (--ntsc).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <algorithm>
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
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
#include <string>
#include <vector>
#include <functional>
#include <thread>
#include <ctime>
#include <dxgi.h>

namespace gp = Gdiplus;

// the language of the window: English or Portuguese (the flags at the top right; launcher.ini "language", else English)
// The launcher's language (2026-12-20: five): 0 English (the default, framework.md 4), 1 Portuguese, 2 French, 3 Spanish, 4 German.
// T(en, pt) picks the text; French, Spanish, German and Italian (21/12) come from launcher_lang.inc by the English (the English when it is not there).
static int g_lang = 0;
static const int kLangCount = 6;   // 21/12: Italian
static bool g_pt = false;   // g_lang == 1 (kept in step by set_lang)
struct LangText { const wchar_t *en, *fr, *es, *de, *it; };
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
    const wchar_t *s = g_lang == 2 ? at->second->fr : g_lang == 3 ? at->second->es : g_lang == 4 ? at->second->de : at->second->it;
    return s && *s ? s : en;
}
static bool g_lang_open = false;   // the language list is open (top right)
// the question before Play when the card chosen by hand is the one inside the processor and this PC has a dedicated one (23/12):
// drawn by the launcher over everything (chosen_card_ok), 3 buttons: play on it, the dedicated card (Graphics card back to Auto) and
// play, back; g_card_pick is the one in focus (the keys), the dedicated card at first
static bool g_card_ask = false;
static int g_card_pick = 1;
static std::wstring g_card_weak, g_card_strong;
static void set_lang(int l) { g_lang = (l % kLangCount + kLangCount) % kLangCount; g_pt = g_lang == 1; }
static const char *lang_code(int l) { static const char *const k[] = {"en", "pt", "fr", "es", "de", "it"}; return k[(l % kLangCount + kLangCount) % kLangCount]; }
static const wchar_t *lang_name(int l) { static const wchar_t *const k[] = {L"English", L"Portugu\u00eas", L"Fran\u00e7ais", L"Espa\u00f1ol", L"Deutsch", L"Italiano"}; return k[(l % kLangCount + kLangCount) % kLangCount]; }
static int lang_of(std::string v) {
    for (char &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char *const codes[] = {"en", "pt", "fr", "es", "de", "it"};
    for (int l = 0; l < kLangCount; ++l) if (v.rfind(codes[l], 0) == 0) return l;
    if (v.rfind("english", 0) == 0) return 0;
    if (v.rfind("portugu", 0) == 0) return 1;
    if (v.rfind("fren", 0) == 0 || v.rfind("fran", 0) == 0) return 2;
    if (v.rfind("span", 0) == 0 || v.rfind("espa", 0) == 0) return 3;
    if (v.rfind("germ", 0) == 0 || v.rfind("deut", 0) == 0) return 4;
    if (v.rfind("ital", 0) == 0) return 5;
    return -1;
}

// The discs this program works with: the program the disc's SYSTEM.CNF boots, and the folder of sdk\game with its entry points and
// patched instructions ("" is sdk\game itself).
struct Disc { const char *program; const wchar_t *sdk; };
#ifdef FFX_PAL
// The five European discs (2026-12-22): the same game, menus and subtitles in one language each (the voices are English on all of
// them). The French and Italian programs are the English one but for one word of data; the German and Spanish ones have 16 more
// instructions (2 at 0x1CEAE8 and 14 at 0x2F7FC0, English addresses), so their entry points and patched instructions are moved to
// match (sdk\game\de-es, made by scripts/shift_addresses.py). Their data and memory are where the English ones are.
static const Disc kDiscs[] = {{"SCES_504.90", L""}, {"SCES_504.91", L""}, {"SCES_504.92", L"\\de-es"}, {"SCES_504.93", L""}, {"SCES_504.94", L"\\de-es"}};
static const wchar_t *edition() {
    return T(L"European edition (PAL)  ·  International content: Dark Aeons, Penance, Expert Sphere Grid",
             L"Edição europeia (PAL)  ·  conteúdo da versão International: Dark Aeons, Penance, Expert Sphere Grid");
}
static const wchar_t *kWrongDisc = L"Final Fantasy X (Europe, SCES-50490 to SCES-50494)";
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
    int shape = 1;       // 0 4:3, 1 stretch (the default; 16:9 is not offered)
    int res = 0;         // the Resolution row: 0 Auto (by the screen), 1 to 4 = 1x to 4x (keys.ini "scale = auto" or the number)
    int text = 2;        // 0 soft, 1 sharp, 2 sharpest
    bool fullscreen = true;
    bool refresh_note = true;  // the game's note at the start on a 60 Hz screen with the game at 50 Hz (keys.ini "refresh_note"; Advanced)
    bool fps = false;    // the speed box in the game's corner (keys.ini "fps"; the quick menu's "Show FPS")
    bool vram = false;   // the video memory line in the game's corner (keys.ini "vram"; the quick menu's "Show VRAM"; 21/12)
    bool detail = true;  // texture detail (on by default since 22/12): the last step brings out the textures' own detail (keys.ini "detail"; blit.wgsl detail_look)
    int distant = 0;     // distant textures: 0 normal, 1 smooth (keys.ini "distant_textures"; gs.wgsl MIN_FILTER, four reads of a texture seen small)
    bool hz60 = false;   // the European disc only: 60 Hz (--ntsc); the default is 50 Hz (--pal), the original PAL speed
    int api = 0;         // 0 Vulkan, 1 Direct3D 12 (PS2_GPU_BACKEND)
    bool dump = false;   // extract the game's textures into games\ffx\textures_dump (PS2_TEX_DUMP), to make an HD pack from
    int volume = 10;     // the game's sound, in tens of percent (keys.ini "volume", 0..100): 10 = 100%
    int icons = 0;       // the button icons in the game's prompts (keys.ini "icons"): 0 auto (the controller's), 1 PlayStation, 2 Xbox
    bool albhed_text = false;  // Al Bhed subtitles translated (keys.ini "albhed_subtitles"; host flag 1, patches/widescreen.toggles: shown only, the save keeps its primers)
    int cheats = 0;      // the Cheats switched on, one bit each (kCheats; keys.ini "cheat_<name> = on"; the game gets them in PS2_CHEATS)
    bool update_check = true;  // once a day, a look on GitHub for a newer version (launcher.ini "update_check"; Advanced)
    int gpu = 0;         // the graphics card: 0 auto (the fastest), else cards()[gpu - 1] (keys.ini "gpu" = its name; Advanced, 21/12)
};
// The Cheats section (2026-12-18; from 19/12 also in the quick menu's Game options, assets\cheats\options.txt): names as in assets\cheats\cheats.txt
struct CheatInfo { const char *name; const wchar_t *en; const wchar_t *pt; };
static const CheatInfo kCheats[] = {
    {"ap2", L"Double AP", L"AP a dobrar"},
    {"apshare", L"AP for the whole party", L"AP para toda a equipa"},
    {"gil2", L"Double gil", L"Gil a dobrar"},
    {"albhed", L"All Al Bhed Primers (added to your save)", L"Todos os Al Bhed Primers (no save)"},
};
static const int kCheatCount = 4;
static std::wstring g_textures;  // the folder of an HD texture pack (its textures_index.tsv), empty: none (PS2_TEX_OVERRIDE_DIR)
static const int kScales[] = {1, 2, 3, 4};  // (6x is gone: the battle's entry stuttered there)
static const int kScaleCount = 4;
static Settings g_set;
// keys.ini says "scale = auto" (or has no scale line): the game picks the resolution by the screen, lowers it to 2x on a graphics chip
// inside the processor and lowers it again when the card does not keep up (window.cpp auto_lower). Since 21/12 "Auto (3x)" is the first
// choice of the Resolution row (before, a resolution picked once could not be put back to Auto: Tiago, 21/12).
// The resolution chosen by default for the screen (its height in pixels, the main display): up to 900 lines 2x (832), up to 1200 lines
// 3x (1248, a 1080p screen), above that 4x (1664). Drawing more lines than the screen shows only costs the graphics card.
static int screen_scale() {
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) || dm.dmPelsHeight == 0) return 3;
    wchar_t t[16];   // FFX_SCREEN_LINES=<lines> (tests): a screen of that height, e.g. 800 as the Steam Deck's
    if (GetEnvironmentVariableW(L"FFX_SCREEN_LINES", t, 16)) dm.dmPelsHeight = static_cast<DWORD>(std::max(1, _wtoi(t)));
    return dm.dmPelsHeight <= 900 ? 1 : dm.dmPelsHeight <= 1200 ? 2 : 3;
}
// the resolution the settings give, as an index in kScales (Auto: by the screen)
static int scale_index() { return g_set.res >= 1 && g_set.res <= kScaleCount ? g_set.res - 1 : screen_scale(); }
// ---- presets (2026-12-20, after VODKA's launcher): resolution, anti-aliasing, look and text at once; "Custom" when the four match none.
// Only the resolution weighs much: Light 2x + FXAA (cheaper than SMAA) and sharp text, Balanced 3x + SMAA, Quality 4x + SMAA. The same
// three in the quick menu (window.cpp presets).
struct Preset { int scale, aa, look, text; };   // scale: index in kScales; aa, look, text as in Settings
static const Preset kPresets[3] = {{1, 1, 2, 1}, {2, 4, 2, 2}, {3, 4, 2, 2}};
static const int kPresetCustom = 3;
static int current_preset() {
    for (int p = 0; p < 3; ++p)
        if (scale_index() == kPresets[p].scale && g_set.aa == kPresets[p].aa && g_set.look == kPresets[p].look && g_set.text == kPresets[p].text) return p;
    return kPresetCustom;
}
static void apply_preset(int p) {
    if (p < 0 || p >= 3) return;
    g_set.res = kPresets[p].scale + 1;
    g_set.aa = kPresets[p].aa;
    g_set.look = kPresets[p].look;
    g_set.text = kPresets[p].text;
}
static int g_preset_shown = kPresetCustom;   // what the Preset row shows (all_rows)
// The defaults: the resolution by the screen; on a small screen (up to 900 lines: 2x, the Steam Deck) the Light preset's FXAA and sharp
// text (the user's choice, 20/12: a few % less work for a small graphics chip, and the launcher opens on a preset, not Custom)
static Settings default_settings() {
    Settings d;
    d.res = 0;
    if (screen_scale() <= 1) d.aa = kPresets[0].aa, d.text = kPresets[0].text;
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
// the game's program is built for this release (recompdata\build\program.ok), and with the disc's effects compiled too (ok)
static bool built_for_release(const std::wstring &marker) {
    std::string id = read_text(g_dir + L"\\sdk\\build_id");
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r' || id.back() == ' ')) id.pop_back();
    const std::string s = read_text(marker);
    return !id.empty() && s.compare(0, id.size(), id) == 0 && exists(game_program());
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
    long long own_mb;  // its own video memory (DXGI's dedicated): under 1 GB, a card inside the processor (as `mb` counts it)
};
static const std::vector<Card> &cards() {
    static std::vector<Card> list;
    static bool done = false;
    if (done) return list;
    done = true;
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
                        if (!seen && !name.empty()) list.push_back({name, m, static_cast<long long>(d.DedicatedVideoMemory / 1048576)});
                    }
                    a->Release();
                }
                f->Release();
            }
        }
        FreeLibrary(dx);
    }
    return list;
}

static void load_settings() {
    const std::string k = read_text(keys_path());
    std::string v;
    // anti-aliasing from three lines: the look's "_edges" (FXAA), taa and smaa; without a smaa line SMAA is on (the game's default too),
    // and on a small screen FXAA with sharp text (default_settings)
    const bool small = screen_scale() <= 1;
    bool edges = small, temporal = false, smaa = !small;
    if (small) g_set.text = kPresets[0].text;
    if (ini_get(k, "look", v)) {
        edges = v.size() > 5 && v.compare(v.size() - 5, 5, "edges") == 0;
        const std::string base = edges ? v.substr(0, v.size() - 5) : v;
        g_set.look = base == "crisp" ? 0 : base == "soft" ? 1 : 2;
    }
    if (ini_get(k, "taa", v)) temporal = v == "on" || v == "1";
    if (ini_get(k, "smaa", v)) smaa = v == "on" || v == "1";
    g_set.aa = smaa ? (temporal ? 5 : 4) : (edges ? 1 : 0) | (temporal ? 2 : 0);
    if (ini_get(k, "shape", v)) g_set.shape = v == "43" || v == "0" || v == "normal" ? 0 : 1;   // 4:3 or stretch (16:9 is not offered: stretch)
    g_set.res = 0;
    if (ini_get(k, "scale", v) && v != "auto") {
        for (int i = 0; i < kScaleCount; ++i) if (v == std::to_string(kScales[i])) g_set.res = i + 1;
        if (v == "6" || v == "8") g_set.res = kScaleCount;  // 4x
    }
    if (ini_get(k, "sharp2d", v)) g_set.text = v == "soft" ? 0 : v == "sharp" ? 1 : 2;
    if (ini_get(k, "fullscreen", v)) g_set.fullscreen = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "fps", v)) g_set.fps = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "vram", v)) g_set.vram = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "detail", v)) g_set.detail = v == "on" || v == "1" || v == "yes";
    if (ini_get(k, "distanttextures", v)) g_set.distant = v == "smooth" || v == "on" || v == "1" ? 1 : 0;
    if (ini_get(k, "refreshnote", v)) g_set.refresh_note = !(v == "off" || v == "0" || v == "no");
    if (ini_get(k, "volume", v)) g_set.volume = std::clamp((std::atoi(v.c_str()) + 5) / 10, 0, 10);
    if (ini_get(k, "icons", v)) g_set.icons = v == "playstation" || v == "ps" || v == "ps2" ? 1 : v == "xbox" ? 2 : 0;
    if (ini_get(k, "albhed_subtitles", v)) g_set.albhed_text = v == "on" || v == "1" || v == "yes" || v == "true";
    g_set.gpu = 0;
    if (ini_get_raw(k, "gpu", v) && squash(v) != "auto")
        for (size_t i = 0; i < cards().size(); ++i)
            if (squash(to_utf8(cards()[i].name)) == squash(v)) g_set.gpu = static_cast<int>(i) + 1;
    g_set.cheats = 0;
    for (int i = 0; i < kCheatCount; ++i)
        if (ini_get(k, std::string("cheat_") + kCheats[i].name, v) && (v == "on" || v == "1" || v == "yes" || v == "true")) g_set.cheats |= 1 << i;
    const std::string l = read_text(launcher_ini());
    if (ini_get(l, "refresh", v)) g_set.hz60 = v != "50";
    if (ini_get(l, "api", v)) g_set.api = v == "dx12" || v == "d3d12" || v == "direct3d12" ? 1 : 0;
    if (ini_get(l, "texturedump", v)) g_set.dump = v == "on" || v == "1";
    if (ini_get(l, "updatecheck", v)) g_set.update_check = !(v == "off" || v == "0" || v == "no");
    std::string raw;
    if (ini_get_raw(l, "textures", raw) && raw != "off") g_textures = from_utf8(raw);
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
    static const char *const kShape[] = {"4:3", "stretch"};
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
    k = ini_set(k, "detail", std::string("detail = ") + (g_set.detail ? "on" : "off"));
    k = ini_set(k, "distanttextures", std::string("distant_textures = ") + (g_set.distant ? "smooth" : "normal"));
    k = ini_set(k, "refreshnote", std::string("refresh_note = ") + (g_set.refresh_note ? "on" : "off"));
    k = ini_set(k, "volume", "volume = " + std::to_string(g_set.volume * 10));
    static const char *const kIcons[] = {"auto", "playstation", "xbox"};
    k = ini_set(k, "icons", std::string("icons = ") + kIcons[std::clamp(g_set.icons, 0, 2)]);
    k = ini_set(k, "albhed_subtitles", std::string("albhed_subtitles = ") + (g_set.albhed_text ? "on" : "off"));
    k = ini_set(k, "gpu", "gpu = " + (g_set.gpu > 0 && g_set.gpu <= static_cast<int>(cards().size()) ? to_utf8(cards()[g_set.gpu - 1].name) : std::string("auto")));
    for (int i = 0; i < kCheatCount; ++i) {
        const std::string key = std::string("cheat_") + kCheats[i].name;
        k = ini_set(k, key, key + " = " + ((g_set.cheats >> i) & 1 ? "on" : "off"));
    }
    write_text(keys_path(), k);
    std::string l = read_text(launcher_ini());
#ifdef FFX_PAL
    l = ini_set(l, "refresh", std::string("refresh = ") + (g_set.hz60 ? "60" : "50"));
#endif
    l = ini_set(l, "api", std::string("api = ") + (g_set.api ? "dx12" : "vulkan"));
    l = ini_set(l, "textures", "textures = " + (g_textures.empty() ? std::string("off") : to_utf8(g_textures)));
    l = ini_set(l, "texturedump", std::string("texture_dump = ") + (g_set.dump ? "on" : "off"));
    l = ini_set(l, "updatecheck", std::string("update_check = ") + (g_set.update_check ? "on" : "off"));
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

struct Row { const wchar_t *label; std::vector<const wchar_t *> values; int *value; bool *toggle; bool folder = false; bool iso = false; bool controls = false; bool cheats = false; int tab = 1; bool preset = false; };
// The settings in four tabs (2026-12-19: 19 rows in one list had grown hard to read): Game, Picture, Controls, Advanced
static int g_tab = 0;
static const int kTabCount = 4;
static const wchar_t *tab_name(int t) {
    switch (t) {
    case 0: return T(L"Game", L"Jogo");
    case 1: return T(L"Picture", L"Imagem");
    case 2: return T(L"Controls", L"Controlos");
    default: return T(L"Advanced", L"Avan\u00e7ado");
    }
}
static std::wstring g_cheats_shown;    // what the Cheats row shows (the ones on, or Off)
static std::wstring g_auto_shown;      // the Resolution row's first choice: "Auto (3x)", the screen's resolution
static std::wstring g_textures_shown;  // what the HD textures row shows (the pack folder's name)
static std::wstring g_iso_shown;       // what the disc image row shows
static std::vector<Row> all_rows() {
    g_auto_shown = std::wstring(L"Auto (") + std::to_wstring(kScales[screen_scale()]) + L"x)";
    if (g_iso.empty()) g_iso_shown = T(L"Game folder (games\\ffx)", L"Pasta do jogo (games\\ffx)");
    else {
        const size_t slash = g_iso.find_last_of(L"\\/");
        g_iso_shown = slash == std::wstring::npos ? g_iso : g_iso.substr(slash + 1);
    }
    static const wchar_t *const kVolumes[] = {L"0%", L"10%", L"20%", L"30%", L"40%", L"50%", L"60%", L"70%", L"80%", L"90%", L"100%"};
    g_preset_shown = current_preset();
    std::vector<Row> r = {
        {T(L"Disc image (.iso)", L"Imagem do disco (.iso)"), {g_iso_shown.c_str()}, nullptr, nullptr, true, true},
        {T(L"Volume", L"Volume"), std::vector<const wchar_t *>(kVolumes, kVolumes + 11), &g_set.volume, nullptr},
        {T(L"Preset", L"Predefini\u00e7\u00e3o"), {T(L"Light (2x)", L"Leve (2x)"), T(L"Balanced (3x)", L"Equilibrado (3x)"), T(L"Quality (4x)", L"Qualidade (4x)"),
                                                 T(L"Custom", L"Personalizado")}, &g_preset_shown, nullptr},
        {T(L"Picture look", L"Estilo da imagem"), {T(L"Sharp", L"Nítida"), T(L"Crisp", L"Pixel a pixel"), T(L"Soft", L"Suave")}, nullptr, nullptr},
        {T(L"Anti-aliasing", L"Anti-aliasing"), {T(L"Off", L"Desligado"), T(L"Edges (FXAA)", L"Contornos (FXAA)"), T(L"Temporal (TAA)", L"Temporal (TAA)"),
                            T(L"Edges + temporal", L"Contornos + temporal"), L"SMAA", T(L"SMAA + temporal", L"SMAA + temporal")},
         &g_set.aa, nullptr},
        {T(L"Picture shape", L"Formato da imagem"), {L"4:3", T(L"Stretch to window", L"Esticar à janela")}, &g_set.shape, nullptr},
        {T(L"Resolution", L"Resolução"), {g_auto_shown.c_str(), L"1x (480p)", L"2x (720p)", L"3x (1080p)", L"4x (1440p / 4K)"}, &g_set.res, nullptr},
        {T(L"Text and menus", L"Texto e menus"), {T(L"Soft", L"Suave"), T(L"Sharp", L"Nítido"), T(L"Sharpest", L"Muito nítido")}, &g_set.text, nullptr},
        {T(L"Texture detail", L"Detalhe das texturas"), {}, nullptr, &g_set.detail},
        {T(L"Distant textures", L"Texturas ao longe"), {T(L"Normal", L"Normais"), T(L"Smooth", L"Suaves")}, &g_set.distant, nullptr},
        {T(L"Full screen", L"Ecrã inteiro"), {}, nullptr, &g_set.fullscreen},
        {T(L"Show FPS", L"Mostrar FPS"), {}, nullptr, &g_set.fps},
        {T(L"Show VRAM", L"Mostrar VRAM"), {}, nullptr, &g_set.vram},
    };
#ifdef FFX_PAL
    r.push_back({T(L"Refresh rate", L"Frequência de atualização"), {}, nullptr, &g_set.hz60});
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
    r.push_back({T(L"Button icons", L"Ícones dos botões"), {T(L"Auto (the controller's)", L"Auto (os do comando)"), L"PlayStation", L"Xbox"}, &g_set.icons, nullptr});
    r.push_back({T(L"HD textures", L"Texturas HD"), {g_textures_shown.c_str()}, nullptr, nullptr, true});
    r.push_back({T(L"Extract textures (for HD packs)", L"Extrair texturas (para packs HD)"), {}, nullptr, &g_set.dump});
    r.push_back({T(L"Tip for 60 Hz screens", L"Aviso de ecrã a 60 Hz"), {}, nullptr, &g_set.refresh_note});
    r.push_back({T(L"Al Bhed subtitles translated", L"Legendas Al Bhed traduzidas"), {}, nullptr, &g_set.albhed_text});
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
    for (Row &w : r) {   // which tab: Game 0, Picture 1 (the rest), Controls 2, Advanced 3
        if (w.iso || w.cheats || w.value == &g_set.volume || w.toggle == &g_set.albhed_text) w.tab = 0;
        else if (w.controls || w.value == &g_set.icons) w.tab = 2;
        else if (w.folder || w.value == &g_set.api || w.value == &g_set.gpu || w.toggle == &g_set.dump || w.toggle == &g_set.refresh_note) w.tab = 3;
        else w.tab = 1;
    }
    return r;
}
static std::vector<Row> rows_of(int tab) {
    std::vector<Row> r;
    for (Row &w : all_rows())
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
    if (!row_changed(r)) return;
    const Settings d = default_settings();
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
    size_t n = 0;
    for (int t = 0; t < kTabCount; ++t) n = std::max(n, rows_of(t).size());
    return n;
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
    const std::string t = read_text(saves_dir() + L"\\gpu_profile.txt");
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
    const int best = advised_scale(load_profile(), from, ms);
    return best ? best - 1 : screen_scale();
}
// The graphics card the game will use (the one with the most video memory, as wgpu's high performance choice): its name and memory in MB.
// A card inside the processor counts the memory it shares too. Read once, with dxgi.dll loaded only here.
static void card_info(std::wstring &name, long long &mb) {
    const std::vector<Card> &list = cards();
    if (g_set.gpu > 0 && g_set.gpu <= static_cast<int>(list.size())) {   // the card chosen in the Graphics card row
        name = list[g_set.gpu - 1].name;
        mb = list[g_set.gpu - 1].mb;
        return;
    }
    name.clear();
    mb = -1;
    for (const Card &c : list)
        if (c.mb > mb) mb = c.mb, name = c.name;
}
// The video memory the game takes by resolution (game + shared, MB): measured on an RTX 4090, 20/12, two saves (1x 0.37-0.40 GB,
// 2x and 3x 0.67-0.69, 4x 0.87-0.89). Most of it does not grow with the resolution; an HD texture pack adds about its size.
static const long long kVramEstimate[5] = {0, 420, 700, 720, 920};
// ---- the sidebar (2026-12-20, after VODKA's launcher): the video memory of the choices, and what the setting in focus does and costs
struct SideInfo {
    std::wstring title, text;                                   // the setting in focus, and what it does
    std::vector<std::pair<std::wstring, std::wstring>> facts;   // "Graphics card: A lot", "Video memory: ~0.7 GB at 3x"
    std::wstring advice;                                        // the resolution for this card (the Picture tab)
    long long vram_need = 0, vram_total = -1;                   // the VRAM box: the choices, and the card
    bool vram_measured = false;
    int vram_scale = 1;
};
static SideInfo g_side;
static std::wstring gb(long long mb) {   // "0.7 GB" ("0,7 GB" in Portuguese)
    wchar_t b[32];
    std::swprintf(b, 32, L"%.1f GB", static_cast<double>(mb) / 1024.0);
    std::wstring t = b;
    if (g_lang != 0) std::replace(t.begin(), t.end(), L'.', L',');
    return t;
}
static std::wstring short_card(std::wstring card) {   // the model is enough: "GTX 1660 SUPER"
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
static void info_for(const Row *r) {
    g_side = SideInfo{};
    const GpuProfile p = load_profile();
    const int sc = kScales[scale_index()];
    std::wstring dx_name;
    long long dx_total = -1;
    card_info(dx_name, dx_total);
    g_side.vram_scale = sc;
    g_side.vram_measured = p.scale[sc].vram > 0;
    g_side.vram_need = g_side.vram_measured ? p.scale[sc].vram : kVramEstimate[sc];
    g_side.vram_total = p.card_mb > 0 ? p.card_mb : dx_total;
    if (r) {
        g_side.title = r->label;
        const wchar_t *gpu = T(L"Graphics card", L"Placa gráfica"), *mem = T(L"Video memory", L"Memória de vídeo"), *cpu = T(L"Processor", L"Processador");
        auto fact = [](const wchar_t *k, const std::wstring &v) { g_side.facts.push_back({k, v}); };
        auto say = [](const wchar_t *en, const wchar_t *pt) { g_side.text = T(en, pt); };
        if (r->preset) {
            say(L"Sets the resolution, anti-aliasing, look and text at once. Changing one of them by hand shows Custom.",
                L"Muda de uma vez a resolução, o anti-aliasing, o estilo e o texto. Mudar uma delas à mão mostra Personalizado.");
            fact(T(L"Light", L"Leve"), T(L"2x · FXAA · sharp text", L"2x · FXAA · texto nítido"));
            fact(T(L"Balanced", L"Equilibrado"), L"3x · SMAA");
            fact(T(L"Quality", L"Qualidade"), L"4x · SMAA");
        } else if (r->iso) {
            say(L"The game's disc: the image in games\\ffx, or one you choose anywhere. Any of the five European discs works (PAL, SCES-50490 to SCES-50494: English, French, German, Italian or Spanish).",
                L"O disco do jogo: a imagem em games\\ffx, ou uma que escolhas noutro sítio. Funciona qualquer um dos cinco discos europeus (PAL, SCES-50490 a SCES-50494: inglês, francês, alemão, italiano ou espanhol).");
        } else if (r->cheats) {
            say(L"Double AP, AP for the whole party, double gil and all the Al Bhed Primers. With any of them on, the achievements count as casual.",
                L"AP a dobrar, AP para toda a equipa, gil a dobrar e todos os Al Bhed Primers. Com algum ligado, as conquistas contam como casuais.");
        } else if (r->controls) {
            say(L"The keyboard keys for each button of the controller. A controller works as it is.",
                L"As teclas do teclado para cada botão do comando. Um comando funciona tal como está.");
        } else if (r->folder) {
            say(L"A folder with an HD texture pack (the one with textures_index.tsv): the game's textures are replaced by sharper ones.",
                L"Uma pasta com um pack de texturas HD (a que tem o textures_index.tsv): as texturas do jogo são trocadas por outras mais nítidas.");
            fact(gpu, cost_word(1));
            fact(mem, T(L"+ about the pack's size", L"+ mais ou menos o tamanho do pack"));
        } else if (r->value == &g_set.volume) {
            say(L"The game's sound, from 0 to 100%.", L"O som do jogo, de 0 a 100%.");
        } else if (r->value == &g_set.res) {
            say(L"How many times the PS2's resolution the game is drawn at. Each step up asks 2 to 4 times more of the graphics card. Auto: by the screen, and a step lower by itself if the card does not keep up.",
                L"Quantas vezes a resolução da PS2 o jogo desenha. Cada passo acima pede 2 a 4 vezes mais à placa gráfica. Auto: pelo ecrã, e um passo abaixo sozinha se a placa não acompanhar.");
            fact(gpu, cost_word(3));
            fact(mem, L"~" + gb(g_side.vram_need) + T(L" at ", L" a ") + std::to_wstring(sc) + L"x");
        } else if (r->value == &g_set.aa) {
            say(L"Smooths the jagged stairs along the edges. SMAA is the cleanest, FXAA a little lighter; the temporal ones also smooth motion but soften the picture.",
                L"Alisa os degraus ao longo dos contornos. O SMAA é o mais limpo e o FXAA um pouco mais leve; os temporais alisam também o movimento, mas desfocam a imagem.");
            fact(gpu, std::wstring(cost_word(1)) + T(L" (SMAA ~5%)", L" (SMAA ~5%)"));
        } else if (r->value == &g_set.shape) {
            say(L"4:3 keeps the original shape, with bars at the sides. Stretch fills the window.",
                L"4:3 mantém o formato original, com barras dos lados. Esticar enche a janela.");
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
            say(L"The button pictures in the game's prompts. Auto follows the controller you plug in.",
                L"Os desenhos dos botões nas indicações do jogo. Auto segue o comando que ligares.");
        } else if (r->toggle == &g_set.fullscreen) {
            say(L"The game fills the screen; off, it opens in a window. F11 switches while you play.",
                L"O jogo ocupa o ecrã inteiro; desligado, abre numa janela. F11 muda durante o jogo.");
            fact(gpu, cost_word(0));
        } else if (r->toggle == &g_set.detail) {
            say(L"The last step brings out the detail inside the textures (walls, clothes, the ground), without halos around the edges.",
                L"O último passo realça o detalhe dentro das texturas (paredes, roupa, o chão), sem halos à volta dos contornos.");
            fact(gpu, cost_word(1));
        } else if (r->value == &g_set.distant) {
            say(L"Smooth: a texture seen small, like a floor running into the distance, is read at four places and averaged, so its pattern does not shimmer. Normal reads it once, like the console.",
                L"Suaves: uma textura vista pequena, como um chão que se perde ao longe, é lida em quatro sítios e a média tira-lhe o tremido. Normais: lida uma vez, como na consola.");
            fact(gpu, T(L"+20% (smooth)", L"+20% (suaves)"));
        } else if (r->toggle == &g_set.fps) {
            say(L"A box in the corner with the pictures a second and the time of each one.",
                L"Uma caixa no canto com as imagens por segundo e o tempo de cada uma.");
            fact(gpu, cost_word(0));
        } else if (r->toggle == &g_set.vram) {
            say(L"A line in the corner with the video memory in use: the game's and the graphics card's. Under the FPS box when that is on.",
                L"Uma linha no canto com a memória de vídeo em uso: a do jogo e a da placa gráfica. Por baixo da caixa dos FPS quando esta está ligada.");
            fact(gpu, cost_word(0));
#ifdef FFX_PAL
        } else if (r->toggle == &g_set.hz60) {
            say(L"50 Hz is the PAL game's own speed. 60 Hz runs it 20% faster, like the American version, and moves more smoothly on a 60 Hz screen.",
                L"50 Hz é a velocidade original do jogo PAL. 60 Hz corre 20% mais depressa, como a versão americana, e o movimento fica mais suave num ecrã de 60 Hz.");
            fact(gpu, L"+20%");
            fact(cpu, L"+20%");
#endif
        } else if (r->toggle == &g_set.albhed_text) {
            say(L"The Al Bhed lines are shown translated, in pink, as if you had all 26 Primers. Your save keeps only the ones you found.",
                L"As falas em Al Bhed aparecem traduzidas, a cor-de-rosa, como se tivesses os 26 Primers. O teu save guarda só os que encontraste.");
        } else if (r->toggle == &g_set.dump) {
            say(L"Saves the game's textures as you play into games\\ffx\\textures_dump, to make an HD pack from. The game runs a little slower.",
                L"Guarda as texturas do jogo enquanto jogas em games\\ffx\\textures_dump, para fazer um pack HD. O jogo fica um pouco mais lento.");
            fact(cpu, cost_word(1));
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
        std::swprintf(b, 320, T(L"Recommended for your screen: %dx. After a while of play, this says what your %ls keeps up with.",
                                L"Recomendado para o teu ecrã: %dx. Depois de jogares um pouco, aqui aparece o que a tua %ls aguenta."), kScales[screen_scale()], card.c_str());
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
static const int kRowH = 37;   // a settings row (44 until the Preset row, 20/12; 40 until Show VRAM, 21/12: the Picture tab has 12 rows and the window stays ~722 high)
static int window_height() { return 106 + kTabsH + static_cast<int>(most_rows()) * kRowH + 16 + 112; }
static float g_scale = 1.0f;
static int S(float v) { return static_cast<int>(v * g_scale + 0.5f); }

// hit areas, in client pixels: rows (arrows and the row), buttons
struct Hit { RECT r; int id; };   // id: 100+row*4 (+2 the row), 900 play, 901 compile, 902 defaults, 903 cancel, 1999 outside an open list, 2000+ its choices
static std::vector<Hit> g_hits;

static gp::Color rgba(int r, int g, int b, int a = 255) { return gp::Color(static_cast<BYTE>(a), static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b)); }
static void round_rect(gp::GraphicsPath &p, float x, float y, float w, float h, float r) {
    p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    p.CloseFigure();
}
static void fill_round(gp::Graphics &g, float x, float y, float w, float h, float r, const gp::Color &c) {
    gp::GraphicsPath p;
    round_rect(p, x, y, w, h, r);
    gp::SolidBrush b(c);
    g.FillPath(&b, &p);
}
static void line_round(gp::Graphics &g, float x, float y, float w, float h, float r, const gp::Color &c, float width = 1.0f) {
    gp::GraphicsPath p;
    round_rect(p, x, y, w, h, r);
    gp::Pen pen(c, width);
    g.DrawPath(&pen, &p);
}
static void text(gp::Graphics &g, const wchar_t *s, float x, float y, float w, float h, float size, const gp::Color &c, int style = gp::FontStyleRegular,
                 gp::StringAlignment align = gp::StringAlignmentNear, const wchar_t *family = L"Segoe UI") {
    gp::FontFamily ff(family);
    gp::Font font(&ff, size, style, gp::UnitPixel);
    gp::SolidBrush b(c);
    gp::StringFormat fmt;
    fmt.SetAlignment(align);
    fmt.SetLineAlignment(gp::StringAlignmentCenter);
    fmt.SetFormatFlags(gp::StringFormatFlagsNoWrap);
    fmt.SetTrimming(gp::StringTrimmingEllipsisCharacter);
    g.DrawString(s, -1, &font, gp::RectF(x, y, w, h), &fmt, &b);
}
// text over several lines in a column w wide: returns the height it took
static float wrap_text(gp::Graphics &g, const wchar_t *s, float x, float y, float w, float size, const gp::Color &c, int style = gp::FontStyleRegular) {
    gp::FontFamily ff(L"Segoe UI");
    gp::Font font(&ff, size, style, gp::UnitPixel);
    gp::SolidBrush b(c);
    gp::StringFormat fmt;
    fmt.SetTrimming(gp::StringTrimmingWord);
    gp::RectF out;
    g.MeasureString(s, -1, &font, gp::RectF(0, 0, w, 10000.0f), &fmt, &out);
    g.DrawString(s, -1, &font, gp::RectF(x, y, w, out.Height + 1), &fmt, &b);
    return out.Height;
}

static const gp::Color kBgTop = rgba(14, 18, 30), kBgBottom = rgba(6, 8, 13), kPanel = rgba(255, 255, 255, 10), kLine = rgba(255, 255, 255, 26),
                       kTitle = rgba(246, 247, 250), kText = rgba(214, 219, 230), kDim = rgba(128, 136, 156), kAccent = rgba(242, 193, 78),
                       kAccentSoft = rgba(242, 193, 78, 34), kValue = rgba(250, 216, 140), kDark = rgba(20, 16, 8), kDanger = rgba(255, 110, 110),
                       kGood = rgba(120, 214, 150);

// the flags (the language list, top right): the United Kingdom for English, Portugal for Portuguese, France, Spain, Germany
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
    gp::GraphicsPath clip;
    round_rect(clip, x, y, w, h, h * 0.18f);
    g.SetClip(&clip);
    if (lang == 1) flag_pt(g, x, y, w, h);
    else if (lang == 2) flag_stripes(g, x, y, w, h, true, rgba(0, 85, 164), rgba(255, 255, 255), rgba(239, 65, 53));
    else if (lang == 3) flag_stripes(g, x, y, w, h, false, rgba(170, 21, 27), rgba(241, 191, 0), rgba(170, 21, 27), 0.25f, 0.5f);
    else if (lang == 4) flag_stripes(g, x, y, w, h, false, rgba(0, 0, 0), rgba(221, 0, 0), rgba(255, 206, 0));
    else if (lang == 5) flag_stripes(g, x, y, w, h, true, rgba(0, 146, 70), rgba(255, 255, 255), rgba(206, 43, 55));
    else flag_uk(g, x, y, w, h);
    if (!chosen) {
        gp::SolidBrush dim(rgba(6, 8, 13, hover ? 70 : 150));
        g.FillRectangle(&dim, x, y, w, h);
    }
    g.ResetClip();
    line_round(g, x - 1.5f, y - 1.5f, w + 3, h + 3, h * 0.22f, chosen ? kAccent : rgba(255, 255, 255, hover ? 90 : 40), chosen ? 1.6f : 1.0f);
}

// The four face buttons of a layout, small and round, ending at `right` (as the quick menu draws them): PlayStation's green triangle, red
// circle, blue cross and pink square; Xbox's Y, B, A and X in their colours. For the "Button icons" row and its list.
static void pad_glyphs(gp::Graphics &g, float right, float cy, float d, bool xbox) {
    static const gp::Color kPs[4] = {rgba(64, 226, 160), rgba(255, 102, 102), rgba(124, 178, 232), rgba(255, 105, 248)};
    static const gp::Color kXb[4] = {rgba(242, 194, 27), rgba(225, 55, 47), rgba(96, 190, 43), rgba(47, 127, 214)};
    static const wchar_t *const kLetters[4] = {L"Y", L"B", L"A", L"X"};
    const float gap = d * 0.25f;
    float x = right - 4 * d - 3 * gap;
    gp::SolidBrush body(rgba(24, 26, 31));
    gp::Pen rim(rgba(110, 116, 128), std::max(1.0f, d / 18.0f));
    for (int k = 0; k < 4; ++k, x += d + gap) {
        g.FillEllipse(&body, x, cy - d / 2, d, d);
        g.DrawEllipse(&rim, x, cy - d / 2, d, d);
        const float cx = x + d / 2, s = d * 0.27f;
        if (xbox) {
            text(g, kLetters[k], x, cy - d / 2, d, d, d * 0.62f, kXb[k], gp::FontStyleBold, gp::StringAlignmentCenter);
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
static std::wstring label_of(int i) { return T(kActions[i].en, kActions[i].pt); }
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
static bool lists(const Row &r) { return !r.toggle && !r.controls; }
static std::vector<std::wstring> choices(const Row &r, int &current) {
    std::vector<std::wstring> c;
    current = -1;
    if (r.iso) {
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
            const int rec = recommended_scale_index();
            for (int k = 0; k < 3; ++k)
                if (kPresets[k].scale == rec) c[static_cast<size_t>(k)] += T(L"  \u00b7  recommended", L"  \u00b7  recomendada");
        }
    }
    return c;
}
static void draw_chevron(gp::Graphics &g, float cx, float cy, float size, const gp::Color &c, bool down) {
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
// Once a day by itself when the launcher opens, or on a click; only the release's name is read (api.github.com, urlmon), nothing is sent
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
static void check_updates() {
    if (g_update == kUpChecking) return;
    wchar_t test[64];
    if (GetEnvironmentVariableW(L"FFX_UPDATE_TEST", test, 64)) { update_answer(test); InvalidateRect(g_win, nullptr, FALSE); return; }
    g_update = kUpChecking;
    InvalidateRect(g_win, nullptr, FALSE);
    std::thread([] {
        std::wstring tag;
        wchar_t dir[MAX_PATH], file[MAX_PATH];
        if (GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"ffx", 0, file)) {
            using Download = HRESULT(WINAPI *)(LPUNKNOWN, LPCWSTR, LPCWSTR, DWORD, LPVOID);
            if (HMODULE um = LoadLibraryW(L"urlmon.dll")) {
                if (auto dl = reinterpret_cast<Download>(reinterpret_cast<void *>(GetProcAddress(um, "URLDownloadToFileW")))) {
                    const std::wstring url = std::wstring(L"https://api.github.com/repos/") + kRepo + L"/releases/latest?t=" + std::to_wstring(GetTickCount64());
                    if (SUCCEEDED(dl(nullptr, url.c_str(), file, 0, nullptr))) {
                        const std::string j = read_text(file);
                        const size_t k = j.find("\"tag_name\"");
                        const size_t colon = k == std::string::npos ? k : j.find(':', k);
                        const size_t q1 = colon == std::string::npos ? colon : j.find('"', colon);
                        const size_t q2 = q1 == std::string::npos ? q1 : j.find('"', q1 + 1);
                        if (q2 != std::string::npos && q2 > q1 + 1 && q2 - q1 < 40) tag = from_utf8(j.substr(q1 + 1, q2 - q1 - 1));
                    }
                }
                FreeLibrary(um);
            }
            DeleteFileW(file);
        }
        PostMessageW(g_win, WM_APP + 7, 0, reinterpret_cast<LPARAM>(new std::wstring(tag)));
    }).detach();
}
static void update_at_start() {   // the answer of the last look; a new look once a day
    const std::string l = read_text(launcher_ini());
    std::string day, tag;
    if (ini_get_raw(l, "update_latest", tag) && !tag.empty()) update_answer(from_utf8(tag));
    if (g_set.update_check && (!ini_get_raw(l, "update_day", day) || std::atoll(day.c_str()) != today())) check_updates();
}

static void paint(HDC dc) {
    RECT rc;
    GetClientRect(g_win, &rc);
    const int W = rc.right, H = rc.bottom;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        gp::Graphics g(mem);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(gp::TextRenderingHintAntiAliasGridFit);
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
                gp::FontFamily ff(L"Segoe UI");
                gp::Font font(&ff, fs, style, gp::UnitPixel);
                gp::RectF out;
                g.MeasureString(t.c_str(), -1, &font, gp::PointF(0, 0), &out);
                tw = out.Width;
                text(g, t.c_str(), ux, vy, tw + static_cast<float>(S(4)), vh, fs, c, style);
                if (id) g_hits.push_back({{static_cast<LONG>(ux), static_cast<LONG>(vy), static_cast<LONG>(ux + tw), static_cast<LONG>(vy + vh)}, id});
            }
            const std::wstring b = T(L"Check for updates", L"Procurar atualiza\u00e7\u00f5es");
            gp::FontFamily ff(L"Segoe UI");
            gp::Font font(&ff, fs, gp::FontStyleRegular, gp::UnitPixel);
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
        const float rowh = static_cast<float>(S(kRowH));
        if (g_mode == kSettings) {
            // the settings on the left, the sidebar on the right (what the setting in focus does and costs, the video memory)
            const float pw_all = pw, side_gap = static_cast<float>(S(16)), side_w = static_cast<float>(S(kSideW));
            const float pw = pw_all - side_gap - side_w;
            {   // the tabs
                const float gap = static_cast<float>(S(8)), th = static_cast<float>(S(36)), tw = (pw - gap * (kTabCount - 1)) / kTabCount;
                for (int t = 0; t < kTabCount; ++t) {
                    const float tx = px + (tw + gap) * static_cast<float>(t);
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
                text(g, r[i].label, px + static_cast<float>(S(26)), y, static_cast<float>(S(260)), rowh, static_cast<float>(S(16)), lit ? kTitle : kText);
                const float right = px + pw - static_cast<float>(S(24));
                if (r[i].toggle) {
                    const bool on = *r[i].toggle;
                    const float tw = static_cast<float>(S(46)), th = static_cast<float>(S(24));
                    const float tx = right - tw, ty = y + (rowh - th) / 2;
#ifdef FFX_PAL
                    if (r[i].toggle == &g_set.hz60)
                        text(g, on ? L"60 Hz" : T(L"50 Hz (original PAL)", L"50 Hz (PAL original)"), tx - static_cast<float>(S(230)), y, static_cast<float>(S(220)), rowh,
                             static_cast<float>(S(14)), on ? kValue : kDim, gp::FontStyleRegular, gp::StringAlignmentFar);
#endif
                    fill_round(g, tx, ty, tw, th, th / 2, on ? kAccent : rgba(78, 84, 100));
                    gp::SolidBrush knob(rgba(250, 250, 252));
                    const float d = th - static_cast<float>(S(6));
                    g.FillEllipse(&knob, on ? tx + tw - d - static_cast<float>(S(3)) : tx + static_cast<float>(S(3)), ty + static_cast<float>(S(3)), d, d);
                    g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(y), static_cast<LONG>(px + pw), static_cast<LONG>(y + rowh)}, id + 2});
                } else {
                    // the value in a field with a chevron: down (a list opens) or right (another page)
                    const int value = r[i].folder || r[i].cheats ? 0 : r[i].value ? *r[i].value : look_index();
                    const float fw = static_cast<float>(S(290)), fh = static_cast<float>(S(32));
                    const float fx = right - fw, fy = y + (rowh - fh) / 2;
                    const bool open = g_open == static_cast<int>(i);
                    fill_round(g, fx, fy, fw, fh, static_cast<float>(S(8)), open ? rgba(255, 255, 255, 30) : lit ? rgba(255, 255, 255, 22) : rgba(255, 255, 255, 12));
                    line_round(g, fx, fy, fw, fh, static_cast<float>(S(8)), open || lit ? rgba(242, 193, 78, 150) : kLine);
                    text(g, r[i].values[static_cast<size_t>(value)], fx + static_cast<float>(S(12)), y, fw - static_cast<float>(S(44)), rowh, static_cast<float>(S(15)),
                         lit || open ? kValue : kText, gp::FontStyleRegular, gp::StringAlignmentNear);
                    draw_chevron(g, fx + fw - static_cast<float>(S(18)), y + rowh / 2, static_cast<float>(S(10)), lit || open ? kAccent : kDim, !r[i].controls);
                    if (r[i].value == &g_set.icons && value > 0) pad_glyphs(g, fx + fw - static_cast<float>(S(34)), y + rowh / 2, static_cast<float>(S(20)), value == 2);
                    g_hits.push_back({{static_cast<LONG>(px), static_cast<LONG>(y), static_cast<LONG>(px + pw), static_cast<LONG>(y + rowh)}, id + 2});
                }
            }
            {   // the sidebar: the VRAM box, then the setting in focus (under the mouse, or the keyboard's)
                const int lit = g_hover >= 100 && g_hover < 900 ? (g_hover - 100) / 4 : g_focus;
                info_for(lit >= 0 && lit < static_cast<int>(r.size()) ? &r[static_cast<size_t>(lit)] : nullptr);
                const float sx = px + pw + side_gap, sy = static_cast<float>(S(106)), pad = static_cast<float>(S(16)), cw = side_w - 2 * pad;
                // as tall as the rows, but never shorter than with 5 rows (the Controls tab has 2: the text was cut, 21/12)
                const float sh = std::max(py + ph - sy, py + rowh * 5 + static_cast<float>(S(16)) - sy);
                const float ah = static_cast<float>(S(80));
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
                std::wstring how = std::wstring(g_side.vram_measured ? T(L"measured here at ", L"medido aqui a ") : T(L"estimate at ", L"estimativa a ")) +
                                   std::to_wstring(g_side.vram_scale) + L"x" + (g_textures.empty() ? L"" : T(L" + the HD textures", L" + as texturas HD"));
                if (full) how = T(L"Too little memory: lower the resolution", L"Pouca memória: baixa a resolução");
                text(g, how.c_str(), sx + pad, sy + static_cast<float>(S(50)), cw, static_cast<float>(S(22)), static_cast<float>(S(12)), full ? kDanger : kDim);
                const float dy = sy + ah + static_cast<float>(S(12)), dh = sh - ah - static_cast<float>(S(12));
                fill_round(g, sx, dy, side_w, dh, static_cast<float>(S(14)), kPanel);
                line_round(g, sx, dy, side_w, dh, static_cast<float>(S(14)), kLine);
                g.SetClip(gp::RectF(sx, dy, side_w, dh));
                float y = dy + static_cast<float>(S(14));
                if (!g_side.title.empty()) {
                    y += wrap_text(g, g_side.title.c_str(), sx + pad, y, cw, static_cast<float>(S(17)), kTitle, gp::FontStyleBold) + static_cast<float>(S(8));
                    y += wrap_text(g, g_side.text.c_str(), sx + pad, y, cw, static_cast<float>(S(13)), kText) + static_cast<float>(S(12));
                    for (const auto &f : g_side.facts) {
                        text(g, f.first.c_str(), sx + pad, y, cw * 0.48f, static_cast<float>(S(22)), static_cast<float>(S(13)), kDim);
                        text(g, f.second.c_str(), sx + pad + cw * 0.4f, y, cw * 0.6f, static_cast<float>(S(22)), static_cast<float>(S(13)), kValue, gp::FontStyleRegular,
                             gp::StringAlignmentFar);
                        y += static_cast<float>(S(22));
                    }
                }
                if (!g_side.advice.empty()) {   // the resolution for this card, at the bottom of the box
                    gp::FontFamily ff(L"Segoe UI");
                    gp::Font font(&ff, static_cast<float>(S(13)), gp::FontStyleRegular, gp::UnitPixel);
                    gp::StringFormat fmt;
                    gp::RectF out;
                    g.MeasureString(g_side.advice.c_str(), -1, &font, gp::RectF(0, 0, cw, 10000.0f), &fmt, &out);
                    const float ay = std::max(y + static_cast<float>(S(12)), dy + dh - static_cast<float>(S(14)) - out.Height);
                    gp::Pen sep(kLine, 1.0f);
                    g.DrawLine(&sep, sx + pad, ay - static_cast<float>(S(8)), sx + side_w - pad, ay - static_cast<float>(S(8)));
                    wrap_text(g, g_side.advice.c_str(), sx + pad, ay, cw, static_cast<float>(S(13)), kAccent);
                }
                g.ResetClip();
            }
            if (g_open >= 0 && g_open < static_cast<int>(r.size())) {   // the open list, over everything
                int current = -1;
                const std::vector<std::wstring> c = choices(r[static_cast<size_t>(g_open)], current);
                const float right = px + pw - static_cast<float>(S(24));
                const float fw = static_cast<float>(S(r[static_cast<size_t>(g_open)].cheats ? 370 : 290)), fh = static_cast<float>(S(32)), ih = static_cast<float>(S(34)), pad = static_cast<float>(S(6));
                const float rowy = py + static_cast<float>(S(8)) + rowh * static_cast<float>(g_open);
                const float lh = ih * static_cast<float>(c.size()) + 2 * pad;
                float ly = rowy + (rowh + fh) / 2 + static_cast<float>(S(4));
                if (ly + lh > static_cast<float>(H) - static_cast<float>(S(94))) ly = rowy + (rowh - fh) / 2 - static_cast<float>(S(4)) - lh;  // no room below: above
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
                    text(g, c[k].c_str(), lx + static_cast<float>(S(34)), iy, fw - static_cast<float>(S(44)), ih, static_cast<float>(S(15)), chosen ? kValue : hot ? kTitle : kText,
                         chosen ? gp::FontStyleBold : gp::FontStyleRegular, gp::StringAlignmentNear);
                    if (r[static_cast<size_t>(g_open)].value == &g_set.icons && k > 0) pad_glyphs(g, lx + fw - static_cast<float>(S(12)), iy + ih / 2, static_cast<float>(S(20)), k == 2);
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
            const bool compiled = fully_built();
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
            const bool ready = fully_built();
            text(g, ready ? T(L"The game is built for this PC.", L"O jogo já está compilado para este PC.")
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
            float bodyh = 0;
            {
                gp::FontFamily ff(L"Segoe UI");
                gp::Font font(&ff, static_cast<float>(S(14)), gp::FontStyleRegular, gp::UnitPixel);
                gp::StringFormat fmt;
                fmt.SetTrimming(gp::StringTrimmingWord);
                gp::RectF out;
                g.MeasureString(body, -1, &font, gp::RectF(0, 0, cw, 10000.0f), &fmt, &out);
                bodyh = out.Height;
            }
            const float dh = pad + titleh + static_cast<float>(S(8)) + bodyh + static_cast<float>(S(18)) + 2 * bh + 2 * gap + ch + pad;
            const float dx = (static_cast<float>(W) - dw) / 2, dy = std::max(static_cast<float>(S(16)), (static_cast<float>(H) - dh) / 2);
            fill_round(g, dx + 2, dy + 4, dw, dh, static_cast<float>(S(14)), rgba(0, 0, 0, 110));   // shadow
            fill_round(g, dx, dy, dw, dh, static_cast<float>(S(14)), rgba(30, 34, 46));
            line_round(g, dx, dy, dw, dh, static_cast<float>(S(14)), rgba(242, 193, 78, 120));
            float y = dy + pad;
            text(g, T(L"This is not the recommended graphics card", L"Esta n\u00e3o \u00e9 a placa gr\u00e1fica recomendada"), dx + pad, y, cw, titleh,
                 static_cast<float>(S(19)), kTitle, gp::FontStyleBold);
            y += titleh + static_cast<float>(S(8));
            wrap_text(g, body, dx + pad, y, cw, static_cast<float>(S(14)), kText);
            y += bodyh + static_cast<float>(S(18));
            struct Choice { const wchar_t *label, *note; gp::Color note_c; float h; };
            const Choice c3[3] = {
                {play_on, T(L"Not recommended: integrated graphics, the game may run slowly.", L"N\u00e3o recomendada: gr\u00e1fica integrada, o jogo pode ficar lento."), kDanger, bh},
                {use_it, T(L"Recommended: dedicated card. Graphics card goes back to Auto.", L"Recomendada: placa dedicada. A Placa gr\u00e1fica volta a Autom\u00e1tica."), kGood, bh},
                {T(L"Cancel", L"Cancelar"), nullptr, kText, ch}};
            const bool over = g_hover >= 3200 && g_hover <= 3202;
            for (int k = 0; k < 3; ++k) {
                const Choice &o = c3[k];
                const bool hot = over ? g_hover == 3200 + k : g_card_pick == k;
                const float bx = dx + pad;
                fill_round(g, bx, y, cw, o.h, static_cast<float>(S(10)), hot ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 12));
                line_round(g, bx, y, cw, o.h, static_cast<float>(S(10)), hot ? kAccent : k == 1 ? rgba(120, 214, 150, 120) : rgba(255, 255, 255, 46), hot ? 2.0f : 1.0f);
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
            text(g, T(L"Preparing the game for this PC", L"A preparar o jogo para este PC"), px + static_cast<float>(S(26)), py + static_cast<float>(S(24)), pw - static_cast<float>(S(52)),
                 static_cast<float>(S(30)), static_cast<float>(S(20)), kTitle);
            text(g, T(L"The game's code is translated from your disc and compiled for this PC, with its spells and effects.", L"O código do jogo é traduzido do teu disco e compilado para este PC, com as magias e efeitos."), px + static_cast<float>(S(26)),
                 py + static_cast<float>(S(58)), pw - static_cast<float>(S(52)), static_cast<float>(S(22)), static_cast<float>(S(14)), kText);
            text(g, T(L"Only once (and after an update): then nothing makes the game wait while you play.", L"Só uma vez (e depois de uma atualização): depois, o jogo nunca fica à espera enquanto jogas."), px + static_cast<float>(S(26)), py + static_cast<float>(S(80)),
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
            if (program_built()) {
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
    BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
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
                    chosen = true;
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
                                T(L"This folder has no texture pack.\n\nChoose a PCSX2 pack's \"replacements\" folder, or a pack made from the textures the "
                                  L"game extracts (\"Extract textures\"), with its textures_index.tsv.",
                                  L"Esta pasta não tem um pack de texturas.\n\nEscolhe a pasta \"replacements\" de um pack do PCSX2, ou um pack feito a partir "
                                  L"das texturas que o jogo extrai (\"Extrair texturas\"), com o seu textures_index.tsv."),
                                L"FFX Recomp", MB_ICONWARNING);
            }
            item->Release();
        }
    }
    dialog->Release();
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
    if (r[row].iso) {
        if (dir < 0) {  // back to the image in games\ffx (when there is one)
            if (!g_disc.empty()) {
                g_iso.clear();
                save_iso();
            }
        } else choose_iso(g_win);
    } else if (r[row].folder) {
        if (dir < 0) g_textures.clear();
        else choose_textures();
    } else if (r[row].preset) {
        const int p = g_preset_shown;
        apply_preset(p == kPresetCustom ? (dir > 0 ? 0 : 2) : (p + dir + 3) % 3);
    } else if (r[row].toggle) { *r[row].toggle = !*r[row].toggle; }
    else {
        const int n = static_cast<int>(r[row].values.size());
        if (r[row].value) *r[row].value = (*r[row].value + dir + n) % n;
        else set_look_index((look_index() + dir + n) % n);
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
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) return false;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    wchar_t self[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(sizeof self / sizeof self[0]));
    const std::wstring exe(self, n);
    std::wstring line = L"\"" + exe + L"\" --prepare \"--game=" + disc_arg() + L"\" --data \"" + g_data + L"\"" + (g_skip_compile ? L" --program-only" : L"");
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
static long run_game(bool wait_and_report) {
    save_settings();
    const std::wstring exe = game_program();
    move_to_savefiles();
    make_dirs(cache_dir());
    std::wstring command = L"\"" + exe + L"\" --disc \"" + disc_arg() + L"\" --window --game-dir \"" + cache_dir() + L"\" --memcard \"" + saves_dir() + L"\\ffx.ps2\"";
#ifdef FFX_PAL
    // always said: a save state keeps the refresh it was made at, and without --pal one made at 60 Hz brought 60 Hz back to a 50 Hz game
    command += g_set.hz60 ? L" --ntsc" : L" --pal";
#endif
    SetEnvironmentVariableW(L"PS2_GPU_BACKEND", g_set.api ? L"dx12" : L"vulkan");
    SetEnvironmentVariableW(L"PS2_LANG", from_utf8(lang_code(g_lang)).c_str());   // the game's quick menu (F1) and key card in the launcher's language
    // the game's own texts (its Game options) in French, Spanish and German (keymap.cpp tr)
    const std::wstring lang_file = g_dir + L"\\assets\\cheats\\options_lang.tsv";
    SetEnvironmentVariableW(L"PS2_LANG_FILE", GetFileAttributesW(lang_file.c_str()) != INVALID_FILE_ATTRIBUTES ? lang_file.c_str() : nullptr);
    SetEnvironmentVariableW(L"PS2_TEX_OVERRIDE_DIR", g_textures.empty() ? nullptr : g_textures.c_str());
    SetEnvironmentVariableW(L"PS2_TEX_DUMP", g_set.dump ? (g_data + L"\\textures_dump").c_str() : nullptr);
    SetEnvironmentVariableW(L"PS2_VU_CXX", compiler_exe().c_str());   // the compiler that comes with the game, for what is first seen while playing
    // the Xbox button icons (gpu.cpp load_button_overlays) come with the game in assets\buttons\xbox: the game's folder (cache) has none
    const std::wstring icons = g_dir + L"\\assets\\buttons\\xbox";
    SetEnvironmentVariableW(L"PS2_BUTTON_ICONS", GetFileAttributesW(icons.c_str()) != INVALID_FILE_ATTRIBUTES ? icons.c_str() : nullptr);
#ifdef FFX_PAL
    // widescreen: the game's HUD textures (gs.cpp wide_hud), drawn in 4:3 in the middle of the 16:9 picture
    SetEnvironmentVariableW(L"PS2_WIDE_HUD_TBP", L"3200-3FFF");
#endif
    // Recomp Achievements (system.cpp): the recomp's id and version for the launcher; it does nothing unless RecompLauncher started the game
    std::string ver = read_text(g_dir + L"\\VERSION");
    while (!ver.empty() && (ver.back() == '\n' || ver.back() == '\r' || ver.back() == ' ')) ver.pop_back();
    SetEnvironmentVariableW(L"PS2_ACH_ID", L"ffx-recomp");
    SetEnvironmentVariableW(L"PS2_ACH_VERSION", from_utf8(ver).c_str());
    // the achievement events' rules on the RAM (system.cpp achievements::events) come with the game in assets\achievements
    const std::wstring events = g_dir + L"\\assets\\achievements\\events.txt";
    SetEnvironmentVariableW(L"PS2_ACH_EVENTS", GetFileAttributesW(events.c_str()) != INVALID_FILE_ATTRIBUTES ? events.c_str() : nullptr);
    // the Cheats switched on (system.cpp cheats::), with their rules from assets\cheats
    std::wstring on;
    for (int i = 0; i < kCheatCount; ++i)
        if ((g_set.cheats >> i) & 1) on += (on.empty() ? L"" : L",") + from_utf8(kCheats[i].name);
    const std::wstring cheat_rules = g_dir + L"\\assets\\cheats\\cheats.txt";
    SetEnvironmentVariableW(L"PS2_CHEATS", on.empty() ? nullptr : on.c_str());
    // Al Bhed subtitles translated: host flag 1, which switches the game's test of the primers found (patches/widescreen.toggles) as if
    // all were found, for the text only: the save keeps its primers, and the letters show in the colour of translated Al Bhed
    SetEnvironmentVariableW(L"PS2_HOST_FLAG1", g_set.albhed_text ? L"1" : nullptr);
    // the rules always go to the game (also with none on): the quick menu's Game options switch the Cheats while the game runs
    SetEnvironmentVariableW(L"PS2_CHEATS_FILE", GetFileAttributesW(cheat_rules.c_str()) == INVALID_FILE_ATTRIBUTES ? nullptr : cheat_rules.c_str());
    // the game's options for the quick menu's Game options page (King, 19/12: from a Steam shortcut the launcher is never seen); the
    // same ones as here, written to keys.ini by the game when they are switched there
    const std::wstring game_options = g_dir + L"\\assets\\cheats\\options.txt";
    SetEnvironmentVariableW(L"PS2_GAME_OPTIONS", GetFileAttributesW(game_options.c_str()) != INVALID_FILE_ATTRIBUTES ? game_options.c_str() : nullptr);
    // the film skip (Triangle twice while a film plays): where the game keeps the frame of the film it shows
    const std::wstring film = g_dir + L"\\assets\\film\\film.txt";
    SetEnvironmentVariableW(L"PS2_FILM_FILE", GetFileAttributesW(film.c_str()) != INVALID_FILE_ATTRIBUTES ? film.c_str() : nullptr);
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
    SetEnvironmentVariableW(L"PS2_EE_LIVE_RESCAN", beside ? L"1" : nullptr);
    SetEnvironmentVariableW(L"PS2_PRE_PROGRESS", beside ? progress_file.c_str() : nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, g_dir.c_str(), &si, &pi)) return -1;
    CloseHandle(pi.hThread);
    if (g_win) ShowWindow(g_win, SW_HIDE);
    const ULONGLONG began = GetTickCount64();
    if (beside) {
        HANDLE game = nullptr;
        DuplicateHandle(GetCurrentProcess(), pi.hProcess, GetCurrentProcess(), &game, SYNCHRONIZE, FALSE, 0);
        std::thread([game, exe] {
            // after the game's own start (it clears the cache's unfinished work folders when it starts)
            if (!game || WaitForSingleObject(game, 20000) != WAIT_TIMEOUT) return;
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
    if (chosen.own_mb >= 1024) return true;
    const Card *faster = nullptr;
    for (const Card &c : list)
        if (c.own_mb >= 1024 && (!faster || c.own_mb > faster->own_mb)) faster = &c;
    if (!faster) return true;
    g_card_weak = short_card(chosen.name), g_card_strong = short_card(faster->name);
    g_card_ask = true, g_card_pick = 1, g_open = -1, g_lang_open = false, g_hover = -1;
    if (g_win) InvalidateRect(g_win, nullptr, FALSE);
    return false;
}
static void launch() {
    if (run_game(true) < 0) {
        MessageBoxW(g_win, T(L"Could not start the game's program (recompdata\\build\\ps2run.exe).", L"Não foi possível iniciar o programa do jogo (recompdata\\build\\ps2run.exe)."),
                    L"FFX Recomp", MB_ICONERROR);
        if (g_win) ShowWindow(g_win, SW_SHOW);
        return;
    }
    DestroyWindow(g_win);
}
static void play() {
    if (!chosen_card_ok()) return;
    launch();
}
static void card_answer(int k) {   // the question before Play: 0 play on the chosen card, 1 Auto (the dedicated card) and play, 2 back
    g_card_ask = false;
    g_hover = -1;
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
    if (w.iso) {
        if (k == 0) choose_iso(g_win);
        else if (!g_disc.empty()) { g_iso.clear(); save_iso(); }
    } else if (w.folder) {
        if (k == 0) choose_textures();
        else g_textures.clear();
    } else if (w.preset) {
        apply_preset(k);   // (Custom: nothing changes)
    } else if (k >= 0 && k < static_cast<int>(w.values.size())) {
        if (w.value) *w.value = k;
        else set_look_index(k);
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
    if (id >= 1200 && id < 1200 + kTabCount) { g_tab = id - 1200; g_focus = 0; g_open = -1; InvalidateRect(g_win, nullptr, FALSE); return; }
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
        g_set = default_settings();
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
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        paint(dc);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        const int h = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (h != g_hover) { g_hover = h; InvalidateRect(w, nullptr, FALSE); }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t);
        SetCursor(LoadCursorW(nullptr, h >= 0 && h != 1999 && h != 3299 ? IDC_HAND : IDC_ARROW));
        return 0;
    }
    case WM_MOUSELEAVE: g_hover = -1; InvalidateRect(w, nullptr, FALSE); return 0;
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
            if (wp == VK_UP) g_card_pick = (g_card_pick + 2) % 3;
            else if (wp == VK_DOWN || wp == VK_TAB) g_card_pick = (g_card_pick + 1) % 3;
            else if (wp == VK_RETURN || wp == VK_SPACE) { card_answer(g_card_pick); return 0; }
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
            on_command(1200 + (g_tab + (back ? kTabCount - 1 : 1)) % kTabCount);
            return 0;
        }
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
    case WM_DESTROY: PostQuitMessage(0); return 0;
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
    bool do_prepare = false, do_play = false, program_only = false;
    std::wstring game_arg, data_arg;
    {
        int argc = 0;
        LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; argv && i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a == L"--prepare") do_prepare = true;
            else if (a == L"--play") do_play = true;
            else if (a == L"--program-only") program_only = true;
            else if (a.rfind(L"--game=", 0) == 0) game_arg = a.substr(7);
            else if (a == L"--game" && i + 1 < argc) game_arg = argv[++i];
            else if (a.rfind(L"--data=", 0) == 0) data_arg = a.substr(7);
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
    g_data = data_arg.empty() ? g_dir + L"\\recompdata" : data_arg;
    while (g_data.size() > 3 && (g_data.back() == L'\\' || g_data.back() == L'/')) g_data.pop_back();
    make_dirs(g_data);
    move_to_savefiles();
    load_language();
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
        if (!game_arg.empty()) g_iso = game_arg;
        else load_iso();
        if (g_disc.empty() && g_iso.empty()) { say("error no disc image (--game=<file>)"); return kBuildWrongDisc; }
        const int code = build_game(disc_arg(), program_only);
        if (g_build_log) std::fclose(g_build_log);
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
        if (!game_arg.empty()) g_iso = game_arg;
        else load_iso();
        load_settings();
        if (!program_built()) return kBuildNotBuilt;
        const long code = run_game(false);
        return code < 0 ? kBuildNotBuilt : static_cast<int>(code);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::wstring others;
    g_disc = find_disc(others);
    load_iso();
    if (!game_arg.empty()) g_iso = game_arg;   // the copy Recomp Launcher passes (--play --game=...)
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
    if (GetEnvironmentVariableW(L"FFX_LAUNCHER_SHOT", shot, MAX_PATH)) {
        wchar_t ut[64];
        if (GetEnvironmentVariableW(L"FFX_UPDATE_TEST", ut, 64)) check_updates();   // (no network in the shots)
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
            g_tab = 3, g_focus = 0;
            save_shot(std::wstring(shot) + L"_tab3_" + from_utf8(lang_code(l)) + L".png");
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
        {   // the Advanced tab with the Graphics card row in focus (21/12)
            set_lang(1);
            g_tab = 3;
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
        {   // the Picture tab with the Resolution row in focus: its cost and the advice for the card (gpu_profile.txt)
            g_tab = 1;
            const std::vector<Row> pr = rows();
            for (size_t i = 0; i < pr.size(); ++i)
                if (pr[i].value == &g_set.res) g_focus = static_cast<int>(i);
            save_shot(std::wstring(shot) + L"_resolution_pt.png");
            set_lang(0);
            save_shot(std::wstring(shot) + L"_resolution_en.png");
            set_lang(1);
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
        gp::GdiplusShutdown(g_gdiplus);
        return 0;
    }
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
