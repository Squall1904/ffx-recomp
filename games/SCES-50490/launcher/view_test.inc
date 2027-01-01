// view_test.inc: the launcher looking at itself, for the tests. The window is never shown.
//   FFX_LAUNCHER_SHOT=<path>    every page and state into <path>_<name>_<language>.png (FFX_SHOT_LANGS=en,de,ja: only these; FFX_SHOT_ONLY=<text>: only names with it in them; FFX_LAUNCHER_SIZE=<dots high>)
//   FFX_LAUNCHER_CHECK=<file>   every control pressed once, by the place it has on the window, and what came of it: "ok ..." or "FAILED ..." lines
//   FFX_LAUNCHER_LOG=<file>     (with the window) how long it took to be there, what it needs of the card and of the memory; <file>.events: what happened when
//   FFX_LAUNCHER_SOUND=<file>   30 seconds of what is heard, with a beep and Play in it, as a .wav
//   FFX_LAUNCHER_MOTES=<path>   the pyreflies at Play: <path>_pointed.png, three pointings side by side, half a second between two pictures; <path>_pressed.png, three times Play, a sixth of a second
//   FFX_LAUNCHER_STAGE=<file>   the campsite is made again from the disc (stage_run.inc) with the game as it is built, and how that went

namespace view_test {
using namespace view;
static std::string facts() {
    char t[600];
    std::snprintf(t, sizeof t, "%sfirst picture after %lld ms, the campsite after %lld ms; window %d x %d, picture %d x %d with %d samples; the card needs %.2f ms a picture; %.0f MB of memory; %d pictures a second\n", g_screen.log.c_str(), g_first_ms, g_ready_ms,
                  g_screen.width(), g_screen.height(), g_screen.picture_width(), g_screen.picture_height(), g_screen.samples_now(), g_screen.worked_ms, memory_mb(), g_shown_fps);
    return t;
}
static std::string g_facts;
static void write_log() {
    wchar_t to[MAX_PATH];
    if (GetEnvironmentVariableW(L"FFX_LAUNCHER_LOG", to, MAX_PATH)) write_text(to, facts());
}
// Where it crashed: the calls on the stack, as places in the program (FFX_LAUNCHER_CRASH=<file>; read with llvm-symbolizer and a program that was not stripped)
static LONG WINAPI crashed(EXCEPTION_POINTERS *e) {
    wchar_t to[MAX_PATH];
    if (!GetEnvironmentVariableW(L"FFX_LAUNCHER_CRASH", to, MAX_PATH)) return EXCEPTION_CONTINUE_SEARCH;
    const HANDLE f = CreateFileW(to, FILE_APPEND_DATA, 0, nullptr, OPEN_ALWAYS, 0, nullptr);
    char t[160];
    DWORD wrote;
    const auto line = [&](const void *at) {
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const wchar_t *>(at), &m)) GetModuleFileNameA(m, name, MAX_PATH);
        const char *const file = std::strrchr(name, '\\');
        WriteFile(f, t, static_cast<DWORD>(std::snprintf(t, sizeof t, "%s +0x%llx\r\n", file ? file + 1 : name, static_cast<unsigned long long>(static_cast<const char *>(at) - reinterpret_cast<const char *>(m)))), &wrote, nullptr);
    };
    WriteFile(f, t, static_cast<DWORD>(std::snprintf(t, sizeof t, "crash %08lx, thread %lu, window's %lu\r\n", e->ExceptionRecord->ExceptionCode, GetCurrentThreadId(), GetWindowThreadProcessId(g_win, nullptr))), &wrote, nullptr);
    CONTEXT c = *e->ContextRecord;
    for (int i = 0; i < 40 && c.Rip; ++i) {
        line(reinterpret_cast<const void *>(c.Rip));
        DWORD64 base = 0, frame = 0;
        void *data = nullptr;
        if (const PRUNTIME_FUNCTION r = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, r, &c, &data, &frame, nullptr);
        else c.Rip = *reinterpret_cast<const DWORD64 *>(c.Rsp), c.Rsp += 8;
    }
    CloseHandle(f);
    return EXCEPTION_EXECUTE_HANDLER;
}
static void settle() {   // until nothing comes or goes any more
    for (int i = 0; i < 600; ++i) {
        frame(g_loading.on ? .001 : .1);
        if (g_loading.on) Sleep(10);
        else if (g_behind == wanted() && g_behind_seen >= 1 && i > 12) break;
    }
}
static bool ready(bool campsite) {
    open_screen(), settle();
    if (campsite && g_behind != kCampsite) g_facts += "no campsite\n";
    return !g_plain;
}
static bool shot(const std::wstring &path) {
    for (int i = 0; i < 14; ++i) frame(i < 12 && g_play_at < 0 ? .05 : 0);   // (what fades in is there; nothing else moves)
    std::vector<unsigned char> dots;
    if (g_plain) {   // what WM_PAINT would draw
        RECT r{};
        GetClientRect(g_win, &r);
        BITMAPINFO b{};
        b.bmiHeader = {sizeof b.bmiHeader, r.right, -r.bottom, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        void *bits = nullptr;
        const HDC dc = CreateCompatibleDC(nullptr);
        const HBITMAP to = CreateDIBSection(dc, &b, DIB_RGB_COLORS, &bits, nullptr, 0);
        const HGDIOBJ was = SelectObject(dc, to);
        paint_plain(dc), GdiFlush();
        dots.assign(static_cast<unsigned char *>(bits), static_cast<unsigned char *>(bits) + static_cast<size_t>(r.right) * r.bottom * 4);
        SelectObject(dc, was), DeleteObject(to), DeleteDC(dc);
        return paint::save_png(path, dots, r.right, r.bottom);
    }
    return g_screen.read(dots) && paint::save_png(path, dots, g_screen.width(), g_screen.height());
}
static Spot *find(int id) {
    for (const LayerNo n : kFromTop) if (on_top(n)) for (Spot &s : g_spots[n]) if (s.id == id) return &s;
    return nullptr;
}
static void look() { for (int i = 0; i < 4; ++i) frame(.2); frame(0); }   // (what fades in is there, as for whoever presses it)
static bool press_id(int id) {   // the mouse goes there and presses
    look();
    Spot *s = find(id);
    if (s && s->b.w <= 0) { focus(s), look(), s = find(id); }   // (scrolled away)
    if (!s || s->b.w <= 0) return false;
    const double x = s->b.x + std::min(s->b.w / 2, 60.0), y = s->b.y + s->b.h / 2;
    point(x, y, true);
    if (g_hover_id != id) return false;
    press(x, y), release(), look();
    return true;
}

static int all_shots(const std::wstring &path) {
    wchar_t v[256];
    std::wstring langs = GetEnvironmentVariableW(L"FFX_SHOT_LANGS", v, 256) ? v : L"en,pt,fr,es,de,it,ja", only = GetEnvironmentVariableW(L"FFX_SHOT_ONLY", v, 256) ? v : L"";
    if (GetEnvironmentVariableW(L"FFX_UPDATE_TEST", v, 256)) check_updates();   // (no network in the shots)
    g_volume_seen = 0;
    ready(campsite::there());
    int failed = 0;
    for (int l = 0; l < kLangCount; ++l) {
        const std::wstring code = from_utf8(lang_code(l));
        if (langs.find(code) == std::wstring::npos) continue;
        set_lang(l), redraw();
        const auto take = [&](const std::wstring &name) {
            if (!only.empty() && name.find(only) == std::wstring::npos) return;
            g_picture = stage::kJoin + 150, g_burn = 3.2;
            failed += !shot(path + L"_" + name + L"_" + code + L".png");
        };
        const auto calm = [&] { g_settings = g_card_ask = g_list.open = g_tip.open = g_notice.open = false, g_ask_all = 0, g_ask60 = -1, g_moved = {}, g_mode = kSettings, g_scenery_run = 0, g_hover_id = g_focus_id = -1, g_keys_used = false, g_play_at = -1, g_night = 0, g_scroll = 0, redraw(); };
        calm(), take(L"home");
        g_hover_id = 1, take(L"home-play"), g_hover_id = 2, g_volume_seen = 1, take(L"home-volume"), g_volume_seen = 0, calm();
        if (Spot *const s = find(14)) s->act(), take(L"home-languages");
        for (const int tab : {0, 2, 1, 5, 3, 4, 6, 7}) {
            const std::wstring name = L"page" + std::to_wstring(tab);
            calm(), open_settings(tab), take(name);
            if (g_scroll_most > 0) g_scroll = g_scroll_most, redraw(), take(name + L"-end"), g_scroll = 0, redraw();
            for (int row = 0; row < 24; ++row) {   // every help text and every list
                look();
                if (Spot *const s = find(5000 + row); s && (only.empty() || only.find(L"help") != std::wstring::npos || only.find(L"list") != std::wstring::npos)) { focus(find(id_of(row, 0))), g_keys_used = false, look(); if (Spot *const t = find(5000 + row)) t->act(), take(name + L"-help" + std::to_wstring(row)); }
                g_tip.open = false, look();
                if (Spot *const s = find(id_of(row, 0)); s && !s->radio && s->act && s->b.h == 40 && !g_drag) {
                    bool field = false;
                    const std::vector<Row> all = rows();
                    field = tab != 4 || row < static_cast<int>(all.size());
                    for (const Row &r : all) if (r.button() && tab != 2 && static_cast<size_t>(row) < all.size() && all[static_cast<size_t>(row)].label == r.label) field = false;
                    if (field) { s->act(); g_drag = nullptr; if (g_list.open) take(name + L"-list" + std::to_wstring(row)); }
                }
                g_list.open = false, redraw();
            }
        }
        calm(), g_card_ask = true, g_card_weak = L"Radeon(TM) Graphics", g_card_strong = L"RTX 4090", take(L"ask-card");
        calm(), g_card_ask = true, g_ask60 = 1, g_ask60_now = 2, g_ask60_ms = 28.8, take(L"ask-60");
        for (const int what : {1, 2}) calm(), g_card_ask = true, g_ask_all = what, take(what == 1 ? L"ask-scenery" : L"ask-films");
        for (const Moved &m : {Moved{2, 1, 1}, Moved{2, 1, 2}, Moved{2, 1, 3}, Moved{1, 2, 4}, Moved{2, 2, 5}, Moved{2, 2, 6}}) calm(), g_card_ask = true, g_moved = m, take(L"ask-moved" + std::to_wstring(m.why));
        calm(), message(T(L"The game", L"O jogo"), std::wstring(T(L"The game ended with code ", L"O jogo terminou com o código ")) + L"3" + T(L".\n\nIts log is in:\n", L".\n\nO registo está em:\n") + L"C:\\Games\\FFX Recomp\\recompdata\\savefiles\\logs"), take(L"notice");
        if (g_behind == kCampsite && !g_screen.card.by_processor)
            for (const double t : {.15, .5, .8, 1.1, 1.8, 2.6}) {   // what happens after Play
                if (!only.empty() && only != L"play") break;
                calm(), look(), g_game_started = true, leave(), g_game_started = true;
                for (double at = 0; at < t; at += 1 / 60.0) frame(1 / 60.0);
                std::vector<unsigned char> dots;
                frame(0), failed += !(g_screen.read(dots) && paint::save_png(path + L"_play" + std::to_wstring(static_cast<int>(t * 1000)) + L"_" + code + L".png", dots, g_screen.width(), g_screen.height()));
                g_screen.motes.back(), g_game_started = false;
            }
        if (only.empty() || only.find(L"pending") != std::wstring::npos || only.find(L"busy") != std::wstring::npos) {
            // long works and the question for a disc: over the campsite, and over the dusk where there is none
            std::shared_ptr<scene::World> kept;
            for (const std::wstring over : {L"busy-", L"pending-"}) {
                if (over == L"pending-") kept = std::move(g_screen.world), g_screen.world.reset(), g_no_world = true;
                calm(), g_disc_missing = true, settle(), take(over + L"disc");
                g_other_discs = L"\n  Final Fantasy X (USA).iso", redraw(), take(over + L"disc-others"), g_other_discs.clear(), g_disc_missing = false;
                calm(), g_mode = kPreparing, g_done = 312, g_total = 1000, g_prog_text = T(L"Compiling the game for this PC: %zu of %zu parts", L"A compilar o jogo para este PC: %zu de %zu partes");
                for (const wchar_t *n : {L"41", L"132"}) if (const size_t at = g_prog_text.find(L"%zu"); at != std::wstring::npos) g_prog_text.replace(at, 3, n);
                redraw(), settle(), take(over + L"build"), g_scenery_run = 1, g_done = 520, redraw(), take(over + L"scenery"), g_scenery_run = 2, g_done = 738, redraw(), take(over + L"films"), calm(), g_prog_text.clear();
            }
            g_screen.world = std::move(kept), g_no_world = false;
            settle();
        }
    }
    write_text(path + L"_facts.txt", g_facts + facts() + std::to_string(failed) + " pictures failed\n");
    close_screen();
    return failed ? 1 : 0;
}

static int check(const std::wstring &to) {
    std::string told;
    int wrong = 0, right = 0;
    const auto ok = [&](const std::string &what, bool is) { told += (is ? "ok " : "FAILED ") + what + (is ? "" : " [pointed at " + std::to_string(g_hover_id) + ", list " + std::to_string(g_list.open) + " of " + std::to_string(g_list.from_id) + ", help " + std::to_string(g_tip.open ? g_tip.id : -1) + ", page " + std::to_string(g_tab) + ", question " + std::to_string(g_card_ask) + "]") + "\n", (is ? right : wrong)++, write_text(to, told); };   // (written each time: a crash shows how far it came)
    g_moved = {}, g_card_ask = false;   // (what this PC's settings had to say at the start)
    g_set = default_settings(), settle_speed(), save_settings();   // (from the same place, whatever the player has chosen)
    ready(true);
    ok("the campsite is there", g_behind == kCampsite);
    const auto said = [&](const char *name) { std::string v; return ini_get_raw(read_text(keys_path()), name, v) ? v : std::string("?"); };
    const auto said_here = [&](const char *name) { std::string v; return ini_get_raw(read_text(launcher_ini()), name, v) ? v : std::string("?"); };
    const auto empty_spot = [&] { point(120, 330, true), press(120, 330), release(), look(); };
    // the volume
    set_volume(.4, true), look();
    ok("the volume is kept", said_here("sound") == "40 on" && std::fabs(loudness() - .4) < 1e-9);
    point(46, 44, true), ok("the slider comes when the button is pointed at", volume_open());
    press(78 + 134 * .7, 44), release(), look(), ok("the slider sets the volume", std::fabs(g_volume - .7) < .01 && said_here("sound") == "70 on");
    ok("off", press_id(2) && loudness() == 0 && said_here("sound") == "70 off"), ok("on again, as loud as before", press_id(2) && std::fabs(loudness() - .7) < .01);
    wheel(46, 44, -1), ok("the wheel over it", std::fabs(g_volume - .65) < .01), set_volume(.4, true);
    // the settings
    ok("the settings open", press_id(13) && g_settings && g_tab == 2);
    ok("in full screen the picture's shape is to be chosen", press_id(id_of(1, 0)) && !g_list.open && said("shape") == "4:3" && press_id(id_of(1, 1)) && said("shape") == "16:9");
    ok("in a window", press_id(id_of(0, 0)) && said("fullscreen") == "off"), ok("in full screen", press_id(id_of(0, 1)) && said("fullscreen") == "on"), press_id(id_of(0, 0));
    ok("the list of sizes opens", press_id(id_of(1, 0)) && g_list.open);
    int at = -1;
    for (size_t i = 0; i < g_list.items.size(); ++i) if (g_list.items[i].text == size_text(2560, 1440)) at = static_cast<int>(i);
    g_list.pick = at, g_list.scroll = -1, redraw(), look();
    ok("a size is taken, with its shape and lines", press_id(300 + at) && said("window_size") == "2560x1440" && said("shape") == "16:9" && said("scale") == "4" && !g_list.open);
    press_id(id_of(1, 0)), ok("and Auto again", press_id(300) && said("window_size") == "auto" && said("scale") == "auto");
    press_id(id_of(1, 0)), g_list.pick = static_cast<int>(g_list.items.size()) - 1, g_list.scroll = -1, redraw(), look(), ok("stretched to the window", press_id(300 + static_cast<int>(g_list.items.size()) - 1) && said("shape") == "stretch"), press_id(id_of(1, 0)), g_list.pick = 0, g_list.scroll = -1, redraw(), look(), press_id(300);
    press_id(id_of(1, 0)), g_list.pick = at, g_list.scroll = -1, redraw(), look(), press_id(300 + at), press_id(id_of(0, 1));
    ok("what the window's size raised does not count in full screen", said("fullscreen") == "on" && g_set.size_w == 2560 && !res_raised()), press_id(id_of(1, 0)), press_id(id_of(0, 0)), ok("and the size is there again in a window, with its shape", g_set.size_w == 2560 && said("shape") == "16:9");
    write_text(keys_path(), ini_set(read_text(keys_path()), "fullscreen", "fullscreen = exclusive")), load_settings(), ok("a word nobody knows is full screen", g_set.fullscreen), save_settings(), ok("and is written as it is", said("fullscreen") == "on");
    g_set = default_settings(), settle_speed(), save_settings(), g_moved = {}, redraw(), look();
    ok("the original frame rate", press_id(id_of(2, 1)) && said("fps60") == "off");
    press_id(id_of(2, 0));
    if (g_card_ask) ok("60 FPS asks first on a slow card", press_id(201));
    ok("unlocked", said("fps60") == "on");
#ifdef FFX_PAL
    if (!ntsc_disc()) for (int k = 0; k < 3; ++k) { const int n = (k + 1) % 3; ok("game speed " + std::to_string(n), press_id(id_of(5, n)) && said_here("speed") == (n == 1 ? "pal" : n == 2 ? "ntsc" : "auto") && g_set.hz60 == (n != 1) && rate() == (n == 1 ? 25 : 30)); }
    else ok("no game speed with the Japanese disc", g_set.speed == 0 && !find(id_of(6, 0)));
#endif
    ok("V-Sync off", press_id(id_of(4, 1)) && said("vsync") == "off"), ok("V-Sync on", press_id(id_of(4, 0)) && said("vsync") == "always");
    const int info = ntsc_disc() ? 5 : 6;
    ok("both boxes", press_id(id_of(info, 0)) && press_id(id_of(info, 1)) && said("fps") == "on" && said("vram") == "on"), press_id(id_of(info, 0)), press_id(id_of(info, 1));
    ok("a help text opens", press_id(5004) && g_tip.open), ok("one at a time", press_id(5001) && g_tip.open && g_tip.id == 5001);
    key(VK_ESCAPE, 0), look(), ok("Escape closes it first", !g_tip.open && g_settings);
    press_id(120), ok("the page back to its defaults", changed_in_tab() == 0);
    // every page, and every row of it that is no file and no folder
    for (int i = 0; i < 4; ++i) ok("page " + std::to_string(i), press_id(100 + i) && g_settings && g_tab == (i == 0 ? 0 : i == 1 ? 2 : i == 2 ? 3 : 4));
    press_id(101);
    for (int i = 0; i < 3; ++i) ok("the word " + std::to_string(i), press_id(110 + i) && g_tab == (i == 0 ? 2 : i == 1 ? 1 : 5));
    for (const int tab : {0, 1, 5, 3, 4, 6, 7}) {
        go(tab), look();
        const std::vector<Row> all = rows();
        int n = 0;
        if (tab == 6) for (size_t i = 0; i < all.size(); ++i) n += all[i].texts ? 2 : 0;   // (the languages come first, discs_page)
        for (size_t i = 0; i < all.size(); ++i) {
            const Row r = rows()[i];
            if (r.texts) continue;
            const std::string name = "page " + std::to_string(tab) + ", " + to_utf8(r.label);
            const int row = n++;
            if (r.controls || r.folder || r.button()) continue;
            if (r.toggle == &g_set.bonus_en) { ok(name + " waits for the Japanese voices", !press_id(id_of(row, 0)) || !g_set.bonus_en); continue; }
            if (r.toggle && r.mod) continue;
            if (r.toggle) {
                const bool was = *r.toggle, a = press_id(id_of(row, was ? 1 : 0)), changed = *r.toggle != was;
                const bool b = press_id(id_of(row, was ? 0 : 1));
                ok(name, a && changed && b && *r.toggle == was);
            } else if (r.cheats) {
                ok(name, press_id(id_of(row, 0)) && press_id(id_of(row, 3)) && g_set.cheats == 9 && said("cheat_ap2") == "on" && press_id(id_of(row, 0)) && press_id(id_of(row, 3)) && !g_set.cheats);
            } else if (r.value == &g_set.voices && voices_source().empty()) continue;   // (asks for a file)
            else if (r.value == &g_set.gpu && all.size() < 2) continue;
            else {
                int current = -1;
                const std::vector<std::wstring> c = choices(r, current);
                const int other = (current + 1) % static_cast<int>(c.size());
                Spot *const s = find(id_of(row, 0));
                bool done = false;
                if (r.value == &g_set.volume) { const int was = g_set.volume; focus(s), key(VK_LEFT, 0), look(), done = g_set.volume == was - 1 && said("volume") == std::to_string(was * 10 - 10), key(VK_RIGHT, 0), look(), done = done && g_set.volume == was; }
                else if (s && s->radio) { done = press_id(id_of(row, other)); int now = -1; choices(rows()[i], now); done = done && now == other && press_id(id_of(row, current)); }
                else { done = press_id(id_of(row, 0)) && g_list.open && g_list.items.size() == c.size() && press_id(300 + other); int now = -1; if (done) choices(rows()[i], now); done = done && now == other; if (r.preset) apply_preset(pc_preset()), save_settings(); else done = done && press_id(id_of(row, 0)) && press_id(300 + current); }
                ok(name, done);
            }
        }
    }
    g_set = default_settings(), settle_speed(), save_settings();
    // the keys of the game
    go(3), look();
    ok("a line of the keyboard waits for a key", press_id(3012) && g_capture == 12), key('K', 0x25 << 16), look(), ok("and takes it", g_capture < 0 && said("cross") == "K");
    ok("the default keys ask once", press_id(3100) && g_confirm_keys && said("cross") == "K" && press_id(3100) && said("cross").find("Enter") == 0);
    // the way back
    g_set.fullscreen = false, save_settings();   // (the list of sizes is there in a window only)
    close_settings(), look(), press_id(13), empty_spot(), ok("beside the settings is the way back", !g_settings);
    press_id(13), point(700, 100, true), press(g_wide - 20, 400), release(), ok("on them it is not", g_settings);
    press_id(id_of(1, 0)), empty_spot(), ok("with a list open it only closes the list", g_settings && !g_list.open), empty_spot(), ok("and the next one goes back", !g_settings);
    press_id(13), ok("Back", press_id(130) && !g_settings);
    ok("Discs", press_id(11) && g_settings && g_tab == 6), key(VK_ESCAPE, 0), ok("Escape goes back", !g_settings), look();
    ok("Mods", press_id(12) && g_tab == 7), close_settings(), look();
    ok("the languages", press_id(14) && g_list.open && press_id(304) && g_lang == 4 && said("language") == "de"), look(), press_id(14), press_id(300), ok("and English again", g_lang == 0);
    // the keys (and a controller, whose buttons are the same) in the settings: down goes from row to row, from the first one on
    open_settings(2), g_keys_used = false, look();
    bool goes = true;
    for (int row = 0; row < 3; ++row) key(VK_DOWN, 0), look(), goes = goes && (g_focus_id - 10000) / 40 == row;
    ok("down goes through the rows", goes), pad(pads::kUp, pads::kPlayStation), look(), ok("a controller goes on from there", (g_focus_id - 10000) / 40 == 1 && g_pad_on && g_pad_kind == pads::kPlayStation);
    pad(pads::kConfirm, 0), look(), ok("it opens a list", g_list.open), pad(pads::kDown, 0), look(), pad(pads::kBack, 0), look(), ok("and closes it", !g_list.open && g_settings);
    pad(pads::kHelp, 0), look(), ok("its help button", g_tip.open && g_tip.id == 5001), pad(pads::kBack, 0), look(), ok("and back from there", !g_tip.open && g_settings);
    pad(pads::kNext, 0), look(), ok("the next page", g_tab == 1), pad(pads::kPrev, 0), look(), ok("the page before", g_tab == 2);
    pad(pads::kBack, 0), look(), ok("back to the first page", !g_settings), pad(pads::kBack, 0), look(), ok("where back does nothing", g_win && !g_settings);
    pad(pads::kDown, 0), look(), ok("it shows Play first", g_focus_id == 1), pad(pads::kUp, 0), look();
    for (int k = 0; k < 8 && g_focus_id != 2; ++k) pad(pads::kLeft, 0), look();
    const double loud = g_volume;
    ok("the volume is reached", g_focus_id == 2), pad(pads::kLeft, 0), look(), ok("and turned down", g_volume < loud - .04), pad(pads::kRight, 0), look();
    no_pad(), g_keys_used = false, g_focus_id = -1, look();
    // the questions
    g_card_ask = true, g_card_weak = L"A", g_card_strong = L"B", redraw(), look(), ok("a question: no", press_id(202) && !g_card_ask);
    g_card_ask = true, g_ask_all = 1, redraw(), look(), key(VK_ESCAPE, 0), ok("a question: Escape", !g_card_ask && !g_ask_all);
    bool answered = false;
    tell_user(L"a", L"b", true, {{L"OK", [&] { answered = true; }}}), look(), key(VK_RETURN, 0), ok("a message: Enter", answered && !g_notice.open);
    // Escape, Backspace and B in every question there is: nothing is changed, nothing is started, nothing opens
    for (const int how : {0, 1, 2}) {
        const auto away = [&] { redraw(), look(), how == 2 ? pad(pads::kBack, pads::kXbox) : (void)key(how ? VK_BACK : VK_ESCAPE, 0), look(); };
        const std::string with = how == 2 ? ": B" : how ? ": Backspace" : ": Escape";
        for (int why = 1; why <= 6; ++why) {
            apply_preset(why == 4 ? 2 : 1), save_settings();
            const std::string was = read_text(keys_path()), mine = said_here("preset_auto");
            g_moved = why == 4 ? Moved{1, 2, 4} : why < 4 ? Moved{2, 1, why} : Moved{2, 2, why}, g_card_ask = true, away();
            ok("the preset was changed, " + std::to_string(why) + with, !g_card_ask && g_moved.why < 0 && read_text(keys_path()) == was && said_here("preset_auto") == mine);
        }
        g_set.fps60 = false, save_settings();
        const std::string was = read_text(keys_path());
        g_card_ask = true, g_ask60 = 1, g_ask60_now = 3, g_ask60_ms = 20, away(), ok("60 FPS on a slow card" + with, !g_card_ask && g_ask60 < 0 && read_text(keys_path()) == was);
        for (const int all : {1, 2}) g_card_ask = true, g_ask_all = all, away(), ok("all the HD pictures, " + std::to_string(all) + with, !g_card_ask && !g_ask_all && g_mode != kPreparing && read_text(keys_path()) == was);
        g_card_ask = true, g_card_weak = L"A", g_card_strong = L"B", away(), ok("the slower card" + with, !g_card_ask && g_play_at < 0 && read_text(keys_path()) == was);
        int first = 0, second = 0, back = 0;
        tell_user(L"a", L"b", true, {{L"OK", [&] { ++first; }}, {L"Open its folder", [&] { ++second; }}}, [&] { ++back; }), away(), ok("a message with two answers" + with, !g_notice.open && !first && !second && back == 1);
        tell_user(L"a", L"b", true, {{L"Close", [&] { ++first; }}}), away(), ok("a message with one" + with, !g_notice.open && first == 1);
        no_pad();
    }
    g_set = default_settings(), settle_speed(), save_settings();
    // a size of the picture: what is chosen for the internal resolution stays where it is enough, and what is raised is said and goes back
    g_set.res = 4, take_size(1920, 1080, 1), ok("a size leaves a finer internal resolution alone", g_set.res == 4 && !res_raised());
    g_set.res = 1, take_size(2560, 1440, 1), ok("and raises one that is too low, and says so", g_set.res == 4 && res_raised()), take_size(1280, 720, 1), ok("a smaller size, a smaller step", g_set.res == 2 && res_raised()), take_size(0, 0, own_shape()), ok("and as it was with Auto", g_set.res == 1 && !res_raised());
    g_set = default_settings(), settle_speed(), save_settings();
    // ... and after a restart
    g_set.res = 1, take_size(2560, 1440, 1), g_res_before = -1, g_res_raised = 0, load_settings(), read_raised(), ok("what was raised is known after a restart", g_set.res == 4 && res_raised()), take_size(0, 0, own_shape()), ok("and goes back then too", g_set.res == 1 && !res_raised());
    g_res_before = -1, read_raised(), ok("once", !res_raised());
    g_set.res = 1, take_size(2560, 1440, 1);
    {
        const int tab = std::exchange(g_tab, 1);
        const std::vector<Row> all = rows();
        for (size_t i = 0; i < all.size(); ++i) if (all[i].value == &g_set.res) choose_row(static_cast<int>(i), 4);
        g_tab = tab;
    }
    ok("one that is chosen by hand stays", g_set.res == 4 && !res_raised()), take_size(0, 0, own_shape()), ok("with every size", g_set.res == 4);
    g_set = default_settings(), settle_speed(), save_settings();
#ifdef FFX_PAL
    {   // the speed of who has played before this was a choice of its own
        const std::string keys = read_text(keys_path()), mine = read_text(launcher_ini());
        const auto speed = [&](const std::string &k, const std::string &l) { write_text(keys_path(), k), write_text(launcher_ini(), l), load_settings(); return g_set.speed; };
        const int fresh = exists(saves_dir() + L"\\ffx.ps2") ? 1 : 0;
        ok("50 Hz stays PAL, 60 is Auto", speed("look = sharp\n", "refresh = 50\n") == 1 && !g_set.hz60 && speed("look = sharp\n", "refresh = 60\n") == 0 && g_set.hz60);
        ok("who has played and has no such line stays at 50", speed("look = sharp\n", "api = vulkan\n") == 1 && speed("scale = 2\n", "") == 1);
        ok("a new player gets the intended speed, also after the language was chosen", speed("", "") == fresh && speed("language = de\n", "update_check = on\n") == fresh);
        write_text(keys_path(), keys), write_text(launcher_ini(), mine), load_settings(), g_moved = {}, g_card_ask = false;
    }
#endif
    // a key that is held, and one that Steam sends for a controller
    {
        int yes = 0;
        constexpr LPARAM held = 0x40000000;
        tell_user(L"a", L"b", true, {{L"Yes", [&] { ++yes; }}, {L"No", [] {}}}), look();
        for (const WPARAM k : {VK_RETURN, VK_SPACE, VK_ESCAPE, VK_BACK}) key(k, held), look();
        ok("a held key does not answer a question", g_notice.open && !yes), key(VK_RETURN, 0), ok("a new press does", !g_notice.open && yes == 1), look();
        open_settings(3), look(), press_id(3012), key(VK_RETURN, held), ok("nor is it taken for the game", g_capture == 12), key(VK_ESCAPE, 0), look(), key(VK_ESCAPE, held), ok("nor does it go back one after the other", g_settings), close_settings(), look();
        pads::g_there = 1, pads::g_used_at = 0;
        ok("a real key is never kept", !from_pad(VK_DOWN, 0, false) && !g_waits.key);
        pads::g_used_at = GetTickCount64(), ok("one that a program sends while a button is down is the pad's", from_pad(VK_ESCAPE, 0, true) && !g_waits.key);
        pads::g_used_at = 0, from_pad(VK_ESCAPE, 0, true), pads::g_used_at = GetTickCount64(), waiting_key(), ok("also when it comes first", !g_waits.key);
        open_settings(2), look(), pads::g_used_at = 0, from_pad(VK_ESCAPE, 0, true), waiting_key(), ok("without a button it waits a moment", g_settings && g_waits.key), Sleep(70), waiting_key(), ok("and counts", !g_settings && !g_waits.key);
        pads::g_there = 0, ok("without a pad it counts at once", !from_pad(VK_DOWN, 0, true)), look();
    }
    // the campsite could not be made: when it is tried again
    {
        const std::string kept = read_text(launcher_ini());
        std::vector<int> tries;
        write_text(launcher_ini(), ini_set(kept, "scene_failed", "scene_failed = 2 1.0.17"));
        const std::string with = campsite::tried_with(disc_arg());
        ok("what the last release wrote down does not count", !campsite::failed_so_far(with).times);
        for (int start = 1; start <= 200; ++start) if (campsite::another_start(), !campsite::failed_so_far(with).starts) tries.push_back(start), campsite::failed(with);
        ok("tried again at later starts, more and more seldom", tries == std::vector<int>{1, 2, 4, 8, 16, 32, 64, 128, 192});
        ok("with another disc at once", !campsite::failed_so_far(with + "x").starts);
        write_text(launcher_ini(), kept);
    }
    // what is read of the disk while the window is there
    const auto reads = [] { IO_COUNTERS c{}; GetProcessIoCounters(GetCurrentProcess(), &c); return c.ReadOperationCount; };
    {
        std::shared_ptr<scene::World> kept = std::move(g_screen.world);
        g_screen.world.reset(), g_no_world = true, look();
        const auto from = reads();
        for (int i = 0; i < 200; ++i) frame(1 / 60.0);
        const auto n = reads() - from;
        ok("no file is read for every picture without a campsite (" + std::to_string(n) + " in 200)", n < 20);
        g_screen.world = std::move(kept), g_no_world = false, settle();
    }
    for (const int tab : {2, 1, 5, 4}) {
        open_settings(tab), look(), look();
        const auto from = reads();
        const ULONGLONG since = GetTickCount64();
        for (int i = 0; i < 40; ++i) draw_layer(kSetL);
        const auto n = reads() - from, ms = GetTickCount64() - since;
        ok("page " + std::to_string(tab) + " drawn 40 times: " + std::to_string(n) + " reads, " + std::to_string(ms / 40.0).substr(0, 4) + " ms each", n < 40);
    }
    close_settings(), look();
    // the words that are kept: the ones a drawing holds stay until it is done
    {
        const paint::Words *const held = &words(L"held", {20});
        for (int i = 0; i < 1600; ++i) words(L"other " + std::to_wstring(i), {20});
        ok("words stay as long as something is drawn with them", paint::g_words.size() > 1500 && held == &words(L"held", {20}));
        paint::tidy(), ok("and go after that", paint::g_words.empty()), redraw(), look();
    }
    // two programs started at the same moment, each with its own environment
    {
        std::atomic<int> mixed{0};
        const auto one = [&](const wchar_t *mine, const wchar_t *other) {
            wchar_t cmd[MAX_PATH];
            GetEnvironmentVariableW(L"ComSpec", cmd, MAX_PATH);
            for (int i = 0; i < 12; ++i) {
                std::string out;
                run(cmd, L"/d /c set FFX_ENV_", out, {std::wstring(L"FFX_ENV_") + mine + L"=1"});
                if (out.find(to_utf8(mine)) == std::string::npos || out.find(to_utf8(other)) != std::string::npos) ++mixed;
            }
        };
        std::thread a(one, L"A", L"B"), b(one, L"B", L"A");
        a.join(), b.join(), ok("two programs do not get each other's environment (" + std::to_string(mixed) + " of 24 did)", !mixed);
    }
    // the sound goes to where Windows' own goes
    if (GetEnvironmentVariableW(L"FFX_LAUNCHER_SILENT", nullptr, 0)) {
        const auto opened = [](int n) { for (int i = 0; i < 60 && sound_out::g_opened < n; ++i) Sleep(50); return sound_out::g_opened >= n; };
        sound_out::g_on = true, sound_out::start();
        if (opened(1)) sound_out::g_told.OnDefaultDeviceChanged(eRender, eConsole, L""), ok("the sound goes on with the device that is the first one now", opened(2));
        sound_out::g_on = false, sound_out::stop();
    }
    // the keys on the first page, and which things are heard
    redraw(), look(), g_keys_used = false, g_focus_id = -1, key(VK_DOWN, 0), ok("the keys begin at Play", g_focus_id == 1 && g_keys_used), key(VK_UP, 0), ok("and go up to the links", g_focus_id >= 10 && g_focus_id < 15), g_keys_used = false, g_focus_id = -1, redraw(), look();
    ok("always 16:9", std::fabs(g_wide / kHigh - 16.0 / 9) < .01);
    ok("no edge to pull at and nothing to maximize", !(GetWindowLongW(g_win, GWL_STYLE) & (WS_THICKFRAME | WS_MAXIMIZEBOX)) && (GetWindowLongW(g_win, GWL_STYLE) & WS_MINIMIZEBOX));
    {   // one good size for each screen
        const auto is = [](int dpi, SIZE room, LONG w, LONG h) { const SIZE s = good_size(dpi, room, {MulDiv(16, dpi, 96), MulDiv(39, dpi, 96)}); return s.cx == w && s.cy == h; };
        ok("1227 x 690 on a screen at 100 %", is(96, {1920, 1032}, 1227, 690) && is(96, {3440, 1392}, 1227, 690)), ok("larger with its scaling", is(144, {3840, 2088}, 1840, 1035) && is(192, {3840, 2064}, 2453, 1380));
        bool fits = true;
        for (const int dpi : {96, 120, 144, 192}) for (const SIZE room : {SIZE{1280, 672}, SIZE{1280, 752}, SIZE{1024, 728}, SIZE{1366, 720}, SIZE{1920, 1020}}) {
            const SIZE f{MulDiv(16, dpi, 96), MulDiv(39, dpi, 96)}, s = good_size(dpi, room, f);
            fits = fits && s.cx + f.cx <= room.cx && s.cy + f.cy <= room.cy && std::abs(s.cx * 9.0 / 16 - s.cy) < 1;
        }
        ok("and smaller where it has no room, always 16:9", fits);
    }
    // Play: the way out, without the game
    if (g_behind == kCampsite) {
        const Box b = play_box();
        point(b.x + 120, b.y + 40, true), ok("Play is pointed at", g_hover_id == 1);
        for (int i = 0; i < 240 && (i < 40 || g_screen.motes.count() < 2); ++i) frame(1 / 60.0);   // (they come when they like: two within four seconds)
        ok("pyreflies come up at its line", g_screen.motes.count() >= 2 && g_screen.motes.count() <= scene::Motes::kOn + 4);
        g_game_started = true, leave(), g_game_started = true;
        for (int i = 0; i < 18; ++i) frame(1 / 60.0);
        ok("the word comes apart into them first", g_screen.motes.count() > 40 && g_night == 0);
        for (int i = 0; i < 72; ++i) frame(1 / 60.0);
        ok("then it is dark", g_night >= 1);
        g_play_at = -1, g_game_started = false, g_screen.motes.back(), settle();
        ok("and it can be seen again", g_night == 0 && g_screen.motes.count() == 0);
    }
    const std::string the_facts = facts();
    {
        scene::Com<ID3D11Device> device;
        *device.out() = g_screen.card.device, device.p->AddRef();
        close_screen(), device.p->AddRef();
        const auto left = device.p->Release();
        ok("the graphics card is given back: nothing of it is held (" + std::to_string(left - 1) + ")", left == 1);
    }
    told += std::to_string(right) + " right, " + std::to_string(wrong) + " wrong\n" + the_facts;
    write_text(to, told);
    return wrong ? 1 : 0;
}

static int strips(const std::wstring &path) {
    ready(true);
    {   // the sword in the middle, and the water and the light behind it: sixteen of the game's pictures, one after the other, in two rows; the first is picture 100 of the recording
        const int x0 = static_cast<int>(540 * g_unit), y0 = static_cast<int>(120 * g_unit), w = static_cast<int>(150 * g_unit), h = static_cast<int>(360 * g_unit);
        std::vector<unsigned char> all(static_cast<size_t>(w * 8) * static_cast<size_t>(h * 2) * 4), dots;
        for (int n = 0; n < 16; ++n) {
            g_picture = 100 + n, frame(0), g_screen.read(dots);
            for (int y = 0; y < h; ++y) std::memcpy(&all[static_cast<size_t>((n / 8 * h + y) * w * 8 + n % 8 * w) * 4], &dots[static_cast<size_t>((y0 + y) * g_screen.width() + x0) * 4], static_cast<size_t>(w) * 4);
        }
        paint::save_png(path + L"_sword.png", all, w * 8, h * 2);
        for (const int n : {0, 100, 108, 400, 700}) g_picture = n, frame(0), g_screen.read(dots), paint::save_png(path + L"_at" + std::to_wstring(n) + L".png", dots, g_screen.width(), g_screen.height());
    }
    const Box b = play_box();
    const int x0 = static_cast<int>((b.x - 30) * g_unit), y0 = static_cast<int>((b.y - 50) * g_unit), w = static_cast<int>((b.w + 60) * g_unit), h = static_cast<int>((b.h + 70) * g_unit), rows = 8, line = 3;
    for (const bool pressed : {false, true}) {
        std::vector<unsigned char> all(static_cast<size_t>((w + line) * 3) * static_cast<size_t>((h + line) * rows) * 4, 150), dots;
        for (int n = 0; n < 3; ++n) {
            g_play_at = -1, g_game_started = false, g_night = 0, g_hover_id = -1, g_screen.motes.back();
            for (int i = 0; i < 90; ++i) frame(1 / 60.0);
            g_hover_id = 1, g_keys_used = false;   // (its seed is another one each time, as for the player)
            if (pressed) {
                for (int i = 0; i < 150; ++i) frame(1 / 60.0);
                g_game_started = true, leave(), g_game_started = true;
            }
            for (int r = 0; r < rows; ++r) {
                for (int i = 0; i < (pressed ? 10 : 30); ++i) frame(1 / 60.0);
                g_screen.read(dots);
                for (int y = 0; y < h; ++y) std::memcpy(&all[static_cast<size_t>((r * (h + line) + y) * (w + line) * 3 + n * (w + line)) * 4], &dots[static_cast<size_t>((y0 + y) * g_screen.width() + x0) * 4], static_cast<size_t>(w) * 4);
            }
        }
        paint::save_png(path + (pressed ? L"_pressed.png" : L"_pointed.png"), all, (w + line) * 3, (h + line) * rows);
    }
    g_screen.close();
    return 0;
}

static int stage_file(const std::wstring &to) {
    const bool ok = campsite::make(campsite::job_for(disc_arg()), [](double) {});
    write_text(to, campsite::g_log);
    return ok ? 0 : 1;
}

static int sound_file(const std::wstring &to) {   // as it would come out of the speakers
    auto s = std::make_shared<stage::Stage>();
    std::FILE *f = _wfopen(campsite::file().c_str(), L"rb");
    const bool read = f && stage::read(f, *s);
    if (f) std::fclose(f);
    if (!read) return 1;
    wchar_t v[16];
    sound::Mixer &m = sound_out::g_mixer;
    m.load(s, start_sound::sound_of_play());
    m.volume(GetEnvironmentVariableW(L"FFX_SOUND_VOLUME", v, 16) ? _wtoi(v) / 100.0 : .4);
    std::vector<float> all(48000 * 30 * 2);
    for (int i = 0; i < 3000; ++i) {
        m.tell(stage::kJoin + i * .3, i / 100.0, true);
        if (i == 1200) m.beep();
        if (i == 2400) m.begin();
        m.mix(&all[static_cast<size_t>(i) * 960], 480);
    }
    std::vector<short> pcm(all.size());
    for (size_t i = 0; i < all.size(); ++i) pcm[i] = static_cast<short>(std::clamp(all[i], -1.0f, 1.0f) * 32767);
    const unsigned bytes = static_cast<unsigned>(pcm.size() * 2), head[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746D66, 16, 0x00020001, 48000, 192000, 0x00100004, 0x61746164, bytes};
    std::string out(reinterpret_cast<const char *>(head), 44);
    out.append(reinterpret_cast<const char *>(pcm.data()), bytes), write_text(to, out);
    return 0;
}
}  // namespace view_test
