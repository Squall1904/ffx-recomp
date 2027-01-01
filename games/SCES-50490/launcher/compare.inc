// The comparison pictures of the Picture pages (the user's idea of 21/12, made 24/12): in the help text of an option, under what it does, a piece of a
// picture of the player's own game with each choice of that option, one after the other. Nothing of the game comes with the launcher: the
// pictures are made on this PC, by the game's program, from the newest quick save (F5). For each choice the program starts in a window that is
// never shown (PS2_WINDOW_HIDDEN), loads the save, draws the same picture a few frames later as the screen would get it (PS2_PRESENT_SHOT) and
// ends: about 2 s each on a fast PC. The launcher then keeps the piece of the picture where the choices differ the most (recompdata\cache\compare)
// and drops the rest. They start being made when the first help text of one is opened, that option first, and never while the game runs.
namespace compare {
struct Shot { const char *name; const char *lines; };   // the lines of keys.ini that are not those of the first one ("Quality": 4x, SMAA, ...)
static const Shot kShots[] = {
    {"base", ""}, {"aa_off", "smaa=off"}, {"fxaa", "smaa=off;look=sharp_edges"}, {"soft", "look=soft"}, {"crisp", "look=crisp"},
    {"x1", "scale=1"}, {"x2", "scale=2"}, {"x3", "scale=3"}, {"text_soft", "sharp_2d=soft"}, {"text_sharp", "sharp_2d=sharp"},
    {"detail_off", "detail=off"}, {"distant", "distant_textures=smooth"}, {"light", "scale=2;smaa=off;look=sharp_edges;sharp_2d=sharp"}, {"box", "shape=4:3"},
    {"hd", "hd_scenery=on;hd_letters=off"}, {"balanced", "scale=3;hd_scenery=on"}, {"quality", "hd_scenery=on;hd_world=on;distant_textures=smooth"},
    {"wide", "shape=16:9"}, {"letters", "hd_letters=on"}, {"slim", "hd_letters=slim"}, {"wide10", "shape=16:10"}};
static const char kBase[] = "scale = 4\nfullscreen = off\nfps = off\nvram = off\nrefresh_note = off\nshape = stretch\nlook = sharp\nsmaa = on\ntaa = off\n"
                            "sharp_2d = sharpest\nhd_scenery = off\ndetail = on\ndistant_textures = normal\nvolume = 0\n";
enum { kPreset, kLook, kAa, kShape, kRes, kText, kHd, kDetail, kDistant, kLetters, kSets };
struct Set { const char *name; bool whole; std::vector<int> shots; int part = 16; };   // the pictures of an option, in the order of its choices; whole: all of the picture; part: else how much of its width (a tenth has whole words in it)
static const Set &set_of(int s) {
    static const Set sets[kSets] = {{"preset", false, {12, 15, 16}}, {"look", false, {0, 4, 3}}, {"aa", false, {1, 2, 0}}, {"shape", true, {13, 17, 20, 0}},
                                    {"res", false, {5, 6, 7, 0}}, {"text", false, {8, 9, 0, 18}, 10}, {"hd", false, {0, 14}}, {"detail", false, {10, 0}}, {"distant", false, {0, 11}}, {"letters", false, {8, 9, 0, 18, 19}, 10}};   // (text, letters: the game's own letters with each of the filters, then the HD ones; the user's idea, 27/12)
    return sets[s];
}
struct Pic { int w = 0, h = 0; std::vector<unsigned char> bgr; };   // 24 bits, the rows padded to 4 bytes
static int stride(int w) { return (w * 3 + 3) & ~3; }
static std::mutex g_lock;
static std::vector<std::shared_ptr<Pic>> g_pics[kSets];   // with g_lock: ready to show
static int g_have[kSets] = {};                            // with g_lock: 0 not yet, 1 there, 2 no difference in this save, 3 could not be made
static std::atomic<int> g_want{-1};                       // the option under the mouse: made first
static std::atomic<bool> g_stop{false}, g_busy{false};
static std::atomic<HANDLE> g_process{nullptr};
static std::thread g_thread;
static bool g_no_save = false;     // there is no quick save to make them from
static std::wstring g_made_from;   // the save they were made (or are being made) from
static int g_shown = -1, g_step = 0;   // the option shown, and which of its choices

static std::wstring folder() { return g_data + L"\\cache\\compare"; }
static bool there(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static void clear_folder(const std::wstring &dir, const wchar_t *what) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + what).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
// Whether a quick save was made with the disc in use: a state starts with the game's memory, which has the program's name in it
// ("cdrom0:\SCES_504.90;1"). The game does not load one of another language's disc.
static bool of_this_disc(const std::wstring &state) {
    static std::wstring image;
    static const Disc *disc = nullptr;
    if (image != disc_arg()) image = disc_arg(), disc = disc_of(image);
    std::FILE *f = disc ? _wfopen(state.c_str(), L"rb") : nullptr;
    if (!f) return !disc;
    std::string start(8192, '\0');
    start.resize(std::fread(start.data(), 1, start.size(), f));
    std::fclose(f);
    const size_t at = start.find("cdrom0:\\");
    return at == std::string::npos || start.compare(at + 8, std::strlen(disc->program), disc->program) == 0;
}
// the newest quick save of this folder made with the disc in use ("quick_<date>_f<frame>.state") and its frame; empty: none
static std::wstring newest_save(unsigned long long &frame) {
    const std::wstring dir = saves_dir() + L"\\states\\";
    wchar_t one[MAX_PATH];   // FFX_COMPARE_SAVE=<name> (tests): that save
    const bool asked = GetEnvironmentVariableW(L"FFX_COMPARE_SAVE", one, MAX_PATH) != 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + (asked ? one : L"quick_*.state")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring best;
    FILETIME when{};
    do {
        const std::wstring name = fd.cFileName;
        const size_t f = name.rfind(L"_f");
        if (f == std::wstring::npos || name.size() < 6 || name.substr(name.size() - 6) != L".state") continue;
        if ((best.empty() || CompareFileTime(&fd.ftLastWriteTime, &when) > 0) && of_this_disc(dir + name)) best = dir + name, when = fd.ftLastWriteTime, frame = std::wcstoull(name.c_str() + f + 2, nullptr, 10);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}
static std::shared_ptr<Pic> read_ppm(const std::wstring &path) {
    std::FILE *f = _wfopen(path.c_str(), L"rb");
    if (!f) return nullptr;
    auto p = std::make_shared<Pic>();
    int top = 0;
    bool ok = std::fscanf(f, "P6 %d %d %d", &p->w, &p->h, &top) == 3 && p->w > 0 && p->h > 0 && p->w <= 16384 && p->h <= 16384 && top == 255;
    if (ok) {
        std::fgetc(f);
        const size_t row = static_cast<size_t>(p->w) * 3;
        p->bgr.resize(static_cast<size_t>(stride(p->w)) * static_cast<size_t>(p->h));
        for (int y = 0; y < p->h && ok; ++y) {
            unsigned char *to = p->bgr.data() + static_cast<size_t>(y) * static_cast<size_t>(stride(p->w));
            ok = std::fread(to, 1, row, f) == row;
            for (size_t x = 0; x < row; x += 3) std::swap(to[x], to[x + 2]);
        }
    }
    std::fclose(f);
    return ok ? p : nullptr;
}
static void write_ppm(const std::wstring &path, const Pic &p) {
    std::FILE *f = _wfopen(path.c_str(), L"wb");
    if (!f) return;
    std::fprintf(f, "P6\n%d %d\n255\n", p.w, p.h);
    std::vector<unsigned char> row(static_cast<size_t>(p.w) * 3);
    for (int y = 0; y < p.h; ++y) {
        const unsigned char *from = p.bgr.data() + static_cast<size_t>(y) * static_cast<size_t>(stride(p.w));
        for (size_t x = 0; x < row.size(); x += 3) row[x] = from[x + 2], row[x + 1] = from[x + 1], row[x + 2] = from[x];
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
}
static std::shared_ptr<Pic> piece(const Pic &from, int x0, int y0, int w, int h) {
    auto p = std::make_shared<Pic>();
    p->w = w, p->h = h;
    p->bgr.resize(static_cast<size_t>(stride(w)) * static_cast<size_t>(h));
    for (int y = 0; y < h; ++y)
        std::memcpy(p->bgr.data() + static_cast<size_t>(y) * static_cast<size_t>(stride(w)),
                    from.bgr.data() + static_cast<size_t>(y0 + y) * static_cast<size_t>(stride(from.w)) + static_cast<size_t>(x0) * 3, static_cast<size_t>(w) * 3);
    return p;
}
static std::shared_ptr<Pic> smaller(const Pic &from, int by) {   // all of the picture, `by` times smaller (the average of by x by)
    auto p = std::make_shared<Pic>();
    p->w = from.w / by, p->h = from.h / by;
    p->bgr.resize(static_cast<size_t>(stride(p->w)) * static_cast<size_t>(p->h));
    for (int y = 0; y < p->h; ++y)
        for (int x = 0; x < p->w; ++x)
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int j = 0; j < by; ++j)
                    for (int i = 0; i < by; ++i) sum += from.bgr[static_cast<size_t>(y * by + j) * static_cast<size_t>(stride(from.w)) + static_cast<size_t>((x * by + i) * 3 + c)];
                p->bgr[static_cast<size_t>(y) * static_cast<size_t>(stride(p->w)) + static_cast<size_t>(x * 3 + c)] = static_cast<unsigned char>(sum / (by * by));
            }
    return p;
}
// The piece where the pictures differ in the most places, added up in squares of 8 pixels: a difference counts from 4 of 255 and at most as 12, so
// a piece full of edges and patterns wins over a few bright windows on a dark wall. False: they differ nowhere to speak of.
static bool best_piece(const std::vector<std::shared_ptr<Pic>> &full, int w, int h, int &x0, int &y0) {
    const int W = full[0]->w, H = full[0]->h, bw = W / 8, bh = H / 8, ww = w / 8, wh = h / 8;
    if (bw <= ww || bh <= wh) return false;
    std::vector<double> sum(static_cast<size_t>(bw + 1) * static_cast<size_t>(bh + 1));
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            unsigned d = 0;
            for (size_t k = 1; k < full.size(); ++k)
                for (int y = by * 8; y < by * 8 + 8; ++y) {
                    const size_t at = static_cast<size_t>(y) * static_cast<size_t>(stride(W)) + static_cast<size_t>(bx) * 24;
                    const unsigned char *a = full[k - 1]->bgr.data() + at, *b = full[k]->bgr.data() + at;
                    for (int x = 0; x < 24; x += 3) {
                        const int m = std::max({std::abs(a[x] - b[x]), std::abs(a[x + 1] - b[x + 1]), std::abs(a[x + 2] - b[x + 2])});
                        if (m > 3) d += static_cast<unsigned>(std::min(m - 3, 12));
                    }
                }
            const size_t i = static_cast<size_t>(by + 1) * static_cast<size_t>(bw + 1) + static_cast<size_t>(bx + 1);
            sum[i] = d + sum[i - 1] + sum[i - static_cast<size_t>(bw + 1)] - sum[i - static_cast<size_t>(bw + 2)];
        }
    double best = 0;
    for (int by = 0; by + wh <= bh; ++by)
        for (int bx = 0; bx + ww <= bw; ++bx) {
            const auto at = [&](int x, int y) { return sum[static_cast<size_t>(y) * static_cast<size_t>(bw + 1) + static_cast<size_t>(x)]; };
            const double v = at(bx + ww, by + wh) - at(bx, by + wh) - at(bx + ww, by) + at(bx, by);
            if (v > best) best = v, x0 = bx * 8, y0 = by * 8;
        }
    return best / (static_cast<double>(w) * h) > 0.05;
}

struct Job { std::wstring save, exe, disc, dir, gpu, compiler, rules, letters; unsigned long long frame = 0; int w = 0, h = 0; bool dx = false, hz60 = false; };
// One picture of the save with the lines of shot `n`, into <dir>\full_<name>.ppm. False when the program could not make it.
static bool make(const Job &j, int n) {
    const std::wstring name = from_utf8(kShots[n].name), done = j.dir + L"\\full_" + name + L".ppm";
    if (there(done)) return true;
    const std::wstring tmp = j.dir + L"\\t";
    make_dirs(tmp);
    std::string keys = kBase;
    if (!j.gpu.empty()) keys += "gpu = " + to_utf8(j.gpu) + "\n";
    std::string lines = kShots[n].lines;
    for (size_t at = 0; at < lines.size();) {
        const size_t end = std::min(lines.find(';', at), lines.size()), eq = lines.find('=', at);
        const std::string key = lines.substr(at, eq - at);
        std::string plain;   // (ini_set finds the names without "_")
        for (char c : key) if (c != '_') plain += c;
        keys = ini_set(keys, plain, key + " = " + lines.substr(eq + 1, end - eq - 1));
        at = end + 1;
    }
    write_text(tmp + L"\\keys.ini", keys);
    CopyFileW((j.save + L".ps2").c_str(), (tmp + L"\\card.ps2").c_str(), FALSE);
    // (the game shows a new picture every second frame or so: of three frames, the first that was one)
    const unsigned long long f = j.frame + 8;
    const std::wstring f3 = std::to_wstring(f) + L"," + std::to_wstring(f + 1) + L"," + std::to_wstring(f + 2);
    Proc p;
    if (!start_proc(p, j.exe, L"--disc " + q(j.disc) + L" --window --game-dir " + q(cache_dir()) + L" --memcard " + q(tmp + L"\\card.ps2") + (j.hz60 ? L" --ntsc" : L" --pal") +
                                  L" --quick-dir " + q(tmp) + L" --no-record --load-state " + q(j.save),
                    {L"PS2_MODS=", L"PS2_MODS_DUMP=", L"PS2_PRESENT_SHOT=" + f3 + L":" + tmp + L"\\s", L"PS2_TEST_FRAMES=" + std::to_wstring(f + 4), L"PS2_WINDOW_HIDDEN=1",
                     L"PS2_WINDOW_SIZE=" + std::to_wstring(j.w) + L"x" + std::to_wstring(j.h), L"PS2_NO_LIMIT=1", L"PS2_PRESENT_PACE=0", L"PS2_EE_LIVE=1",
                     // HD scenery: the pictures it needs are made while the program waits, and kept for the game
                     L"PS2_HD_SCENERY_NET=" + g_dir + L"\\assets\\effects\\hd-scenery.net", L"PS2_HD_SCENERY_DIR=" + g_data + L"\\cache\\hd_scenery", L"PS2_HD_SCENERY_WAIT=1", L"PS2_TEX_SEND_MS=0",
                     std::wstring(L"PS2_GPU_BACKEND=") + (j.dx ? L"dx12" : L"vulkan"), L"SDL_AUDIODRIVER=dummy", L"PS2_WIDE_HUD_TBP=3200-3FFF", L"PS2_HD_LETTERS_FILE=" + j.letters, L"PS2_WIDE_RULES=" + j.rules, L"PS2_VU_CXX=" + j.compiler}))
        return false;
    g_process.store(p.process);
    const ULONGLONG began = GetTickCount64();
    for (;;) {   // (as finish() of build_game.inc, but it gives up after 90 s (5 minutes for the HD scenery, made there), or when the launcher wants to go on)
        const bool ended = drain(p);
        if (p.text.size() > 65536) p.text.erase(0, p.text.size() - 65536);
        if (WaitForSingleObject(p.process, ended ? 1000 : 30) == WAIT_OBJECT_0) break;
        if (g_stop || GetTickCount64() - began > (std::strstr(kShots[n].lines, "hd_scenery=on") ? 300000u : 90000u)) TerminateProcess(p.process, 9);
    }
    g_process.store(nullptr);
    CloseHandle(p.process);
    CloseHandle(p.out);
    bool ok = false;
    for (unsigned long long k = f; k < f + 3; ++k) {   // (the program numbers them as they were shown, "s_001_<frame>.ppm": of the ones of a frame, the last)
        const std::vector<std::wstring> made = files_in(tmp, (L"s*_" + std::to_wstring(k) + L".ppm").c_str());
        if (!ok && !g_stop && !made.empty()) ok = MoveFileExW((tmp + L"\\" + made.back()).c_str(), done.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
        for (const std::wstring &m : made) DeleteFileW((tmp + L"\\" + m).c_str());
    }
    return ok;
}
static std::wstring piece_path(const std::wstring &dir, int s, size_t i) { return dir + L"\\" + from_utf8(set_of(s).name) + L"_" + std::to_wstring(i) + L".ppm"; }
static void tell() { if (g_win) PostMessageW(g_win, WM_APP + 9, 0, 0); }
static void put(int s, int have, std::vector<std::shared_ptr<Pic>> pics = {}) {
    {
        std::lock_guard<std::mutex> l(g_lock);
        g_have[s] = have;
        g_pics[s] = std::move(pics);
    }
    tell();
}
static void work(Job j) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    make_dirs(j.dir);
    // what they were made from: another save, screen or version of these pictures makes them again
    const std::string from = "3 " + to_utf8(j.save.substr(j.save.find_last_of(L'\\') + 1)) + " " + std::to_string(j.w) + "x" + std::to_string(j.h) + (j.dx ? " dx12" : "") + "\n";
    if (read_text(j.dir + L"\\from.txt") != from) {
        clear_folder(j.dir, L"*.*");
        write_text(j.dir + L"\\from.txt", from);
    }
    for (int s = 0; s < kSets; ++s) {   // the ones there from another time
        std::vector<std::shared_ptr<Pic>> pics;
        for (size_t i = 0; i < set_of(s).shots.size(); ++i)
            if (auto p = read_ppm(piece_path(j.dir, s, i))) pics.push_back(p);
        if (pics.size() == set_of(s).shots.size()) put(s, 1, pics);
        else if (there(j.dir + L"\\" + from_utf8(set_of(s).name) + L".none")) put(s, 2);
    }
    int failed = 0;
    while (!g_stop && failed < 2) {
        int s = -1;
        {
            std::lock_guard<std::mutex> l(g_lock);
            const int want = g_want;
            if (want >= 0 && want < kSets && !g_have[want]) s = want;
            for (int k = 0; k < kSets && s < 0; ++k)
                if (!g_have[k]) s = k;
        }
        if (s < 0) break;
        std::vector<std::shared_ptr<Pic>> full;
        for (int n : set_of(s).shots) {
            if (g_stop || !make(j, n)) break;
            auto p = read_ppm(j.dir + L"\\full_" + from_utf8(kShots[n].name) + L".ppm");
            if (!p || (!full.empty() && (p->w != full[0]->w || p->h != full[0]->h))) break;
            full.push_back(p);
        }
        if (g_stop) break;
        if (full.size() != set_of(s).shots.size()) { put(s, 3); ++failed; continue; }
        std::vector<std::shared_ptr<Pic>> pics;
        if (set_of(s).whole) for (const auto &p : full) pics.push_back(smaller(*p, std::max(1, p->w / 640)));
        else {
            const int w = full[0]->w / set_of(s).part / 8 * 8, h = w * 5 / 8 / 8 * 8;
            int x0 = 0, y0 = 0;
            if (best_piece(full, w, h, x0, y0)) for (const auto &p : full) pics.push_back(piece(*p, x0, y0, w, h));
        }
        for (size_t i = 0; i < pics.size(); ++i) write_ppm(piece_path(j.dir, s, i), *pics[i]);
        if (pics.empty()) write_text(j.dir + L"\\" + from_utf8(set_of(s).name) + L".none", "");
        put(s, pics.empty() ? 2 : 1, pics);
    }
    bool all = true;
    {
        std::lock_guard<std::mutex> l(g_lock);
        for (int k = 0; k < kSets; ++k) all = all && g_have[k];
    }
    if (all) clear_folder(j.dir, L"full_*.ppm");   // (kept when stopped before the end: the next time goes on from there)
    // the folder the program worked in (its keys.ini, a copy of the save's memory card, its logs)
    remove_tree(j.dir + L"\\t");
    g_busy = false;
    tell();
}
// The Picture tab is open (a timer, twice a second): starts making them when there is something to make
static void start() {
    static ULONGLONG looked = 0;
    if (g_busy || !fully_built() || GetTickCount64() - looked < 3000) return;
    looked = GetTickCount64();
    Job j;
    j.save = newest_save(j.frame);
    g_no_save = j.save.empty();
    if (g_no_save || g_made_from == j.save) return;
    g_made_from = j.save;
    if (g_thread.joinable()) g_thread.join();
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    const bool known = EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth >= 640 && dm.dmPelsHeight >= 480;
    j.w = known ? static_cast<int>(std::min<DWORD>(dm.dmPelsWidth, 3840)) : 1920, j.h = known ? static_cast<int>(std::min<DWORD>(dm.dmPelsHeight, 2160)) : 1080;
    j.exe = game_program(), j.disc = disc_arg(), j.dir = folder(), j.compiler = compiler_exe(), j.dx = g_set.api != 0;
#ifdef FFX_PAL
    j.hz60 = g_set.hz60 || ntsc_disc(), j.rules = rules_file(L"widescreen", L"rules.txt"), j.letters = rules_file(L"letters", L"letters.txt");
#else
    j.hz60 = true;
#endif
    if (g_set.gpu > 0 && g_set.gpu <= static_cast<int>(cards().size())) j.gpu = cards()[static_cast<size_t>(g_set.gpu - 1)].name;
    {
        std::lock_guard<std::mutex> l(g_lock);
        for (int s = 0; s < kSets; ++s) g_have[s] = 0, g_pics[s].clear();
    }
    g_stop = false;
    g_busy = true;
    g_thread = std::thread(work, j);
}
static void stop() {   // before the game starts, and at the end: the program that makes them must be gone
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    g_busy = false;
    g_made_from.clear();   // (the launcher stays open, after "Compile again": it goes on from where it was)
}
// the option of a row (-1: none), its choice now, and what its choices are called
static int set_of_row(const Row &r) {
    return r.preset ? kPreset : r.value == &g_set.aa ? kAa : r.value == &g_set.shape ? kShape : r.value == &g_set.res ? kRes : r.value == &g_set.text ? kText :
           r.toggle == &g_set.hd ? kHd : r.value == &g_set.letters ? kLetters : r.toggle == &g_set.detail ? kDetail : r.value == &g_set.distant ? kDistant : !r.value && !r.toggle && !r.folder && !r.cheats && !r.controls && !r.button() && r.label && r.tab == 1 ? kLook : -1;
}
static std::wstring label(int s, int i, bool &chosen) {
    chosen = false;
    switch (s) {
    case kPreset: chosen = shown_preset() == i; return preset_text(i);
    case kLook: chosen = look_index() == i; return i == 0 ? T(L"Sharp", L"Nítida") : i == 1 ? T(L"Crisp", L"Pixel a pixel") : T(L"Soft", L"Suave");
    case kAa: chosen = g_set.aa == (i == 2 ? 4 : i); return i == 0 ? T(L"Off", L"Desligado") : i == 1 ? T(L"Edges (FXAA)", L"Contornos (FXAA)") : L"SMAA";
    case kShape: chosen = g_set.shape == i; return i == 0 ? L"4:3" : i == 1 ? L"16:9" : i == 2 ? L"16:10" : T(L"Stretch to window", L"Esticar à janela");
    case kRes: chosen = scale_index() == i; return i == 0 ? L"1x (416p)" : i == 1 ? L"2x (832p)" : i == 2 ? L"3x (1248p)" : L"4x (1664p)";
    case kText:
    case kLetters: {   // the game's own letters with each filter, then the HD ones (the same with every filter)
        const std::wstring filter = i == 0 ? T(L"Soft", L"Suave") : i == 1 ? T(L"Sharp", L"Nítido") : T(L"Sharpest", L"Muito nítido");
        chosen = i < 3 ? g_set.text == i && (s == kText || !g_set.letters) : s == kText ? g_set.letters != 0 : g_set.letters == i - 2;
        return i == 4 ? T(L"HD, slim (1.0.13)", L"HD finas (1.0.13)") : i == 3 ? (s == kText ? T(L"HD letters", L"Letras em HD") : L"HD") : s == kText ? filter : L"PS2 \u00B7 " + filter;
    }
    case kHd: chosen = g_set.hd == (i == 1); return i == 0 ? T(L"Off", L"Desligado") : T(L"On", L"Ligado");
    case kDetail: chosen = g_set.detail == (i == 1); return i == 0 ? T(L"Off", L"Desligado") : T(L"On", L"Ligado");
    default: chosen = g_set.distant == i; return i == 0 ? T(L"Normal", L"Normais") : T(L"Smooth", L"Suaves");
    }
}
static bool tick() {   // the next choice's picture; false when nothing on the window changes
    if (g_shown < 0) return false;
    ++g_step;
    std::lock_guard<std::mutex> l(g_lock);
    return g_have[g_shown] == 1;
}
static void shows(int s) { if (s != g_shown) g_shown = s, g_step = 0, g_want = s; }   // the option whose help text is open; -1: none
static const wchar_t *why_not(int have) {
    return g_no_save ? T(L"Make a quick save (F5) while you play, and the choices are compared here in a picture of your own game.", L"Faz um save rápido (F5) durante o jogo, e as escolhas são comparadas aqui numa imagem do teu próprio jogo.")
         : have == 2 ? T(L"No difference in your last quick save.", L"Sem diferença no teu último save rápido.")
         : have == 0 && g_busy ? T(L"Preparing the comparison...", L"A preparar a comparação...") : nullptr;
}
static int have_of(int s, std::shared_ptr<Pic> *p = nullptr, int *i = nullptr) {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_have[s] == 1 && p) *i = g_step % static_cast<int>(g_pics[s].size()), *p = g_pics[s][static_cast<size_t>(*i)];
    return g_have[s];
}
constexpr double kCaption = 28;
// How high the option's picture is, `w` wide and with that much room (0: nothing to show)
static double height(int s, double w, double room) {
    if (s < 0) return 0;
    std::shared_ptr<Pic> p;
    int i = 0;
    const int have = have_of(s, &p, &i);
    if (have != 1) { const wchar_t *const say = why_not(have); return say ? paint::words(say, {16, 22}, w, true).h + 4 : 0; }
    const double h = std::min(room - kCaption, w * p->h / p->w);
    return h < 60 ? 0 : h + kCaption;
}
static void draw(paint::Layer &l, int s, const paint::Box &b) {
    std::shared_ptr<Pic> p;
    int i = 0;
    const paint::Colour quiet = paint::rgb(169, 154, 133), ink = paint::rgb(244, 234, 219), amber = paint::rgb(247, 185, 87);
    if (const int have = have_of(s, &p, &i); have != 1) {
        if (const wchar_t *const say = why_not(have)) l.put(paint::words(say, {16, 22}, b.w, true), b.x, b.y, quiet);
        return;
    }
    const double h = b.h - kCaption;
    const bool whole = set_of(s).whole;
    const double w = whole ? std::min(b.w, h * p->w / p->h) : b.w, x = b.x + (b.w - w) / 2;
    // a piece fills the box: what does not fit in its height is left out above and below; each dot stays a square
    const double sh = whole ? p->h : p->w * h / b.w, sy = whole ? 0 : (p->h - sh) / 2;
    std::vector<unsigned char> dots(static_cast<size_t>(p->w) * static_cast<size_t>(p->h) * 4, 255);
    for (int y = 0; y < p->h; ++y) for (int k = 0; k < p->w; ++k) std::memcpy(&dots[(static_cast<size_t>(y) * static_cast<size_t>(p->w) + static_cast<size_t>(k)) * 4], &p->bgr[static_cast<size_t>(y) * static_cast<size_t>(stride(p->w)) + static_cast<size_t>(k) * 3], 3);
    l.picture(dots, p->w, p->h, {0, sy, static_cast<double>(p->w), sh}, {x, b.y, w, h}, !whole && p->w <= w);
    // under it, the name of the choice shown (with a tick when it is the one set) and where the picture comes from
    bool chosen = false;
    const std::wstring name = label(s, i, chosen) + (chosen ? L"  \u2713" : L"");
    l.put(paint::words(name, {17}, b.w * .6), b.x, b.y + h + 5, chosen ? amber : ink);
    const paint::Words &from = paint::words(T(L"your last quick save", L"o teu último save rápido"), {15});
    l.put(from, b.x + b.w - from.w, b.y + h + 6, quiet);
}
}  // namespace compare
