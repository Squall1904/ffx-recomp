// view_run.inc: the launcher's window as it lives. What is behind the words: the campsite once all of it is there, a loading screen until then, and a dusk of our own as long as this PC has none (before the
// first disc, and while the first one is prepared). A picture for every refresh of the screen, or as many as the game's own when "Original" is chosen; none while the window is minimized or covered. Then the mouse, the keys, and Play.
namespace view {
enum Behind { kNothing, kLoading, kCampsite, kDusk };
static scene::Screen g_screen;
static bool g_plain = false;                      // no Direct3D at all: the window is painted by Windows itself
static bool g_still = false;                      // Windows is set to show no movement
static Behind g_behind = kNothing;
static double g_behind_seen = 0;                  // how much of it is seen: one goes, the other comes
static double g_picture = stage::kJoin, g_burn = 0, g_dusk_clock = 0;
static double g_home = 1, g_set_seen = 0, g_set_way = 1, g_darker = 1, g_volume_seen = 0, g_pointed = 0, g_top_seen = 0, g_night = 0, g_ground = 0;   // how far each change has come
static bool g_held = false;                      // the campsite stands still: the PC has other work
static bool g_game_started = false, g_dirty = true, g_once = false;
static long long g_first_ms = -1, g_ready_ms = -1;   // from the start of the program: the first picture of the window, and of the campsite (for the log)
static ULONGLONG g_began = GetTickCount64();
static int g_drawn_w = 0;
static HANDLE g_game = nullptr;
static ULONGLONG g_game_since = 0;

static double memory_mb() {
    using Ask = BOOL(WINAPI *)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
    PROCESS_MEMORY_COUNTERS_EX m{};
    const auto ask = reinterpret_cast<Ask>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo")));
    return ask && ask(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m), sizeof m) ? static_cast<double>(m.PrivateUsage) / 1048576 : 0;
}
// (tests) FFX_LAUNCHER_LOG=<file>: what happened when, in milliseconds since the program began, and what the launcher needed of the memory then
static void mark(const std::string &what) {
    static const std::wstring to = [] { wchar_t v[MAX_PATH]; return std::wstring(GetEnvironmentVariableW(L"FFX_LAUNCHER_LOG", v, MAX_PATH) ? v : L""); }();
    if (to.empty()) return;
    if (std::FILE *f = _wfopen((to + L".events").c_str(), L"ab")) std::fprintf(f, "%7lld ms  %4.0f MB  sound to %.3f  %s\n", static_cast<long long>(GetTickCount64() - g_began), memory_mb(), static_cast<double>(sound_out::g_peak.exchange(0)), what.c_str()), std::fclose(f);
}

static void photo(const std::wstring &path) { if (std::vector<unsigned char> dots; g_screen.is_open() && g_screen.read(dots)) paint::save_png(path, dots, g_screen.width(), g_screen.height()); }

// ---- loading: everything on a thread of its own, and nothing is shown before all of it is there
struct Loading {
    std::thread thread;
    std::atomic<bool> on{false}, done{false};
    std::atomic<int> share{0};   // in thousandths
    std::shared_ptr<scene::World> world;
    std::string why;
} static g_loading;
static bool g_no_world = false;  // it could not be loaded
static bool to_play() { static Known<bool> built; return !g_disc_missing && g_mode != kPreparing && built.get([] { return program_built(); }); }   // there is a game to play (whether there is a campsite is another question: wanted)
static void load() {
    if (g_loading.on || g_no_world || !campsite::there()) return;
    if (g_loading.thread.joinable()) g_loading.thread.join();
    g_loading.on = true, g_loading.done = false, g_loading.share = 0, g_loading.world.reset(), g_loading.why.clear();
    ID3D11Device *const device = g_screen.card.device;
    g_loading.thread = std::thread([device] {
        const auto tell = [](double f) { g_loading.share = static_cast<int>(f * 1000); };
        std::string &why = g_loading.why;
        auto s = std::make_shared<stage::Stage>();
        std::FILE *f = _wfopen(campsite::file().c_str(), L"rb");
        const bool read = f && stage::read(f, *s);
        if (f) std::fclose(f);
        tell(.12);
        if (!read) why = "stage.bin cannot be read";
        else {
            sound_out::g_mixer.load(s, start_sound::sound_of_play());
            tell(.3);
            if (device) {
                if (!g_screen.programs.make(device, false)) why = g_screen.programs.why;
                tell(.5);
                auto w = std::make_shared<scene::World>();
                if (why.empty() && !w->make(device, s, [&](double k) { tell(.5 + .48 * k); })) why = "not enough memory on the graphics card";
                // what is on the card now is not needed here a second time (the lights, the ribbon and the flights are: they are drawn and heard from here)
                std::vector<stage::Texture>().swap(s->textures);
                for (stage::Person &p : s->people) std::vector<stage::i16>().swap(p.places), std::vector<float>().swap(p.st), std::vector<stage::u8>().swap(p.colour), std::vector<stage::i8>().swap(p.normal);   // (the people themselves stay, with how many corners they have: scene.inc Body, pose)
                std::vector<stage::Corner>().swap(s->corners), std::vector<stage::u32>().swap(s->index);
                if (why.empty()) g_loading.world = std::move(w);
            }
        }
        tell(1), g_loading.done = true;
    });
}
static void loaded() {   // on the window's thread: put in place and drawn once, unseen
    g_loading.thread.join(), g_loading.on = false, g_loading.done = false;
    if (!g_loading.world) {
        g_no_world = true, g_screen.log += "no campsite: " + g_loading.why + "\n";
        if (g_loading.why.find("stage.bin") == 0) DeleteFileW(campsite::file().c_str()), ++g_files, g_no_world = false, campsite::damaged();   // (made again)
        return;
    }
    g_screen.motes.back(), g_screen.world = std::move(g_loading.world);
    scene::Look l;
    l.picture = g_picture, l.burn = g_burn;
    g_screen.draw_unseen(l);
}
// The campsite stays whatever goes on: a build, another disc and an update lie over it. The dusk of our own is for a PC that has none yet or where it cannot be read, and
// for the works that need the graphics card for themselves: all the HD scenery, all the HD films. One that was made anew meanwhile, from another disc or by "Compile again", shows the same scene: it is taken at the next start, so that nothing jumps
static Behind wanted() {
    if (!g_screen.is_open() || (g_mode == kPreparing && g_scenery_run)) return kDusk;
    if (g_screen.world) return kCampsite;
    return g_loading.on || (campsite::there() && !g_no_world) ? kLoading : kDusk;
}

// ---- a picture
static double rate() { return g_set.hz60 || ntsc_disc() ? 30 : 25; }   // how many the game itself makes in a second
static void go_to(double &v, double to, double seconds, double dt) { v = to > v ? std::min(to, v + dt / seconds) : std::max(to, v - dt / seconds); }
static std::vector<std::array<double, 2>> places_in_the_word() {   // where the pyreflies can rise from: many places in the letters of Play, more than are needed, in dots of the window
    std::vector<std::array<double, 2>> r;
    const paint::Outline &o = play_word();
    const Box b = play_box();
    const double s = play_size(), x0 = b.x + (b.w - o.width * s) / 2, y0 = b.y + 14 + 3 * s;
    std::vector<D2D1_RECT_F> box;
    double all = 0;
    for (const auto &g : o.shapes) { D2D1_RECT_F q{}; g->GetBounds(nullptr, &q), box.push_back(q), all += (q.right - q.left) * (q.bottom - q.top); }
    const auto chance = [] { return g_screen.motes.chance(); };
    for (int guard = 0; !box.empty() && static_cast<int>(r.size()) < 3 * scene::Motes::kOut && guard < 9000; ++guard) {
        double z = chance() * all;
        size_t k = 0;
        while (k + 1 < box.size() && z > (box[k].right - box[k].left) * (box[k].bottom - box[k].top)) z -= (box[k].right - box[k].left) * (box[k].bottom - box[k].top), ++k;
        const D2D1_POINT_2F p{static_cast<float>(box[k].left + chance() * (box[k].right - box[k].left)), static_cast<float>(box[k].top + chance() * (box[k].bottom - box[k].top))};
        BOOL in = FALSE;
        if (SUCCEEDED(o.shapes[k]->FillContainsPoint(p, nullptr, &in)) && in) r.push_back({(x0 + p.x * s) * g_unit, (y0 + p.y * s) * g_unit});
    }
    return r;
}
static bool layer_seen(LayerNo n, double &seen, double &aside) {
    const Shown s = shown();
    const double leaving = g_play_at >= 0 ? stage::soft((g_now - g_play_at) / .8) : 0, there = g_behind == kLoading || g_behind == kNothing ? 0 : g_behind_seen;
    aside = 0;
    switch (n) {
    case kTitleL: seen = s == kAsk || s == kNotice ? 0 : g_home * (g_play_at >= 0 ? 1 - stage::soft((g_now - g_play_at - stage::kDarkFrom) / .8) : 1) * (g_behind == kLoading ? .55 : 1); break;
    case kHomeL: seen = g_home * there * (1 - leaving) * (s == kBusy || s == kAsk || s == kNotice ? 0 : 1); break;
    case kPlayL: seen = g_home * there * (s == kHome ? 1 : 0); break;
    case kSetL: seen = s == kAsk || s == kNotice ? 0 : g_set_seen, aside = 36 * g_set_way; break;
    case kBackL: seen = s == kAsk || s == kNotice ? 0 : g_set_seen; break;
    case kVolL: seen = (s == kAsk || s == kNotice ? 0 : there) * (.62 + .38 * g_volume_seen) * (1 - leaving); break;
    case kAskL: seen = on_top(kAskL) ? (s == kBusy || s == kNoDisc ? there : 1) * g_top_seen : 0; break;
    case kPopL: seen = on_top(kPopL) ? 1 : 0; break;
    case kFpsL: seen = g_set.fps && g_behind == kCampsite && g_volume_seen <= 0 ? 1 - leaving : 0; break;
    default: seen = 0;
    }
    return seen > .002;
}
static paint::Layer g_slider;
static void draw_volume_slider(double seen) {   // it moves with the mouse: its own small layer, made anew each time
    paint::Layer &l = g_slider;
    if (seen <= .002) return;
    const double x = 70, w = 150;
    const int pw = static_cast<int>(w * g_unit), ph = static_cast<int>(44 * g_unit);
    if (!l.begin(pw, ph, g_unit)) return;
    const double v = loudness() > 0 ? g_volume : 0, from = 8, wide = w - 16;
    l.fill({from, 20.5, wide, 3}, with(kInk, .45)), l.fill({from, 20.5, wide * v, 3}, kAmber), l.fill({from + wide * v - 4.5, 12.5, 9, 19}, kInk);
    l.shadow(5, 1, rgb(0, 0, 0, .6)), l.end();
    if (!g_plain) g_screen.layer(l.view(g_screen), {std::floor(x * g_unit), std::floor(22 * g_unit), static_cast<double>(pw), static_cast<double>(ph)}, seen);
}
static void start_the_game();
static void frame(double dt) {   // a picture of the window. dt: seconds since the last one
    g_now += dt;
    const Shown s = shown();
    // what changes goes on
    if (g_behind == kCampsite && !g_screen.world) g_behind = kNothing, g_behind_seen = 0;
    const Behind want = wanted();
    if (want != g_behind) {
        go_to(g_behind_seen, 0, g_behind == kNothing || g_behind == kLoading ? .05 : .4, dt);
        if (g_behind_seen <= 0) g_behind = want, g_once = false, g_top_seen = 0;
        if (want == kLoading) load();
    } else go_to(g_behind_seen, 1, g_behind == kLoading ? .25 : g_still ? .01 : .9, dt);
    if (g_loading.on && g_loading.done) loaded();
    if (g_ready_ms < 0 && g_behind == kCampsite) g_ready_ms = static_cast<long long>(GetTickCount64() - g_began), mark("the campsite is there");
    const double quick = g_still ? .001 : 1;
    go_to(g_home, s == kSettings_ ? 0 : 1, .3 * quick, dt), go_to(g_set_seen, s == kSettings_ ? 1 : 0, .25 * quick, dt), go_to(g_volume_seen, volume_open() ? 1 : 0, .15 * quick, dt), go_to(g_top_seen, on_top(kAskL) ? 1 : 0, .2 * quick, dt);
    g_set_way += ((s == kSettings_ ? 0 : 1) - g_set_way) * (1 - std::exp(-dt * 13 / quick));   // (comes in quickly and settles)
    g_darker += ((s == kSettings_ ? 0 : 1) - g_darker) * (1 - std::exp(-dt * 9 / quick));
    const double since = g_play_at >= 0 ? g_now - g_play_at : -1;
    const bool over = g_hover_id == 1 || (g_keys_used && g_focus_id == 1);
    g_pointed += ((over && since < 0 ? 1 : 0) - g_pointed) * (1 - std::exp(-dt * 12 / quick));
    g_night = since < stage::kDarkFrom ? since < 0 ? std::max(0.0, g_night - dt / .6) : 0 : std::min(1.0, (since - stage::kDarkFrom) / (g_still ? .01 : stage::kDarkFor));
    // while the PC is busy with a long work it stands still if it cannot be smooth: better than in jerks, and nothing is taken from the work
    const bool busy = g_mode == kPreparing;
    static double beat = 0, slow_for = 0;
    if (!busy) g_held = false, beat = slow_for = 0;
    else if (!g_held && g_behind == kCampsite && g_behind_seen >= 1) beat = beat > 0 ? beat + (dt - beat) * .05 : dt, slow_for = beat > .07 ? slow_for + dt : 0, g_held = slow_for > 3;
    const double ground_was = g_ground;
    go_to(g_ground, s == kBusy || s == kNoDisc ? 1 : 0, .35 * quick, dt);
    const bool moves = !g_still && !g_screen.card.by_processor && !g_held;
    if (g_behind == kCampsite && moves) g_picture += dt * rate(), g_burn += dt;
    g_dusk_clock += g_still ? 0 : dt;
    sound_out::g_rate = rate();
    sound_out::g_mixer.tell(g_picture, g_burn, g_behind == kCampsite && g_behind_seen > .02);
    // the layers that changed
    for (int n = 0; n < kLayers; ++n) {
        double seen = 0, aside = 0;
        if (g_layer[n].old && layer_seen(static_cast<LayerNo>(n), seen, aside)) draw_layer(static_cast<LayerNo>(n));
    }
    if (g_plain) { InvalidateRect(g_win, nullptr, FALSE); return; }
    // the picture behind them
    scene::Look l;
    l.picture = g_set.fps60 ? g_picture : std::floor(g_picture), l.burn = g_burn, l.since_play = g_still ? -1 : since, l.darker = g_darker, l.night = g_behind == kCampsite ? g_night : 0, l.ground = stage::soft(g_ground), l.ground_x = g_ground_x, l.ground_y = g_ground_y, l.drawn_clock = g_dusk_clock;
    if (g_behind == kCampsite) {
        const Box line = play_line();
        const auto a = g_screen.fit.console(line.x * g_unit, line.y * g_unit), b = g_screen.fit.console(line.right() * g_unit, line.y * g_unit);
        if (moves) g_screen.motes.step(*g_screen.world->s, dt, a[0], b[0], a[1], over && since < 0 && s == kHome, s != kHome, since);
    }
    const bool by_hand = (g_screen.card.by_processor || g_held) && g_ground == ground_was;   // (the processor draws the campsite once; the dusk too)
    if (g_behind == kCampsite || g_behind == kDusk)
        if (!by_hand || !g_once || g_screen.width() != g_drawn_w) g_screen.draw_picture(l, g_behind == kCampsite), g_once = true, g_drawn_w = g_screen.width();
    const double seen_behind = g_behind == kLoading || g_behind == kNothing ? 0 : stage::soft(g_behind_seen) * (g_behind == kCampsite ? 1 : 1 - g_night);
    if (!g_screen.begin_window(seen_behind)) return;
    const auto dots = [](const Box &b) { return scene::Screen::Rect{b.x * g_unit, b.y * g_unit, b.w * g_unit, b.h * g_unit}; };
    if (g_behind == kLoading) g_screen.line(dots({play_line().x, play_line().y - 12, play_line().w, 24}), g_unit, g_behind_seen, 0, g_loading.share / 1000.0);
    for (const LayerNo n : {kTitleL, kHomeL, kPlayL, kAskL, kFpsL, kVolL, kSetL, kBackL, kPopL}) {
        double seen = 0, aside = 0;
        if (!layer_seen(n, seen, aside)) continue;
        if (n == kPlayL) {   // the line of light under the word, and the word: it dissolves when it is pressed
            const Box b = play_line();
            const double wide = b.w * (1 + .12 * g_pointed), gone = since >= 0 ? stage::soft(since / stage::kMelt) : 0;
            g_screen.line(dots({b.x - (wide - b.w) / 2, b.y + .75 - 12, wide, 24}), g_unit, seen * (since >= 0 ? 1 - stage::soft(since / stage::kMelt * 1.6) : 1), g_pointed);
            if (gone < 1 && since < stage::kMelt) g_screen.layer(g_layer[n].view(g_screen), dots(g_box[n]), seen, since >= 0 ? std::max(.0001, gone) : 0, g_pointed, g_box[n].w, g_box[n].h);
            continue;
        }
        Box b = g_box[n];
        b.x += std::floor(aside * g_unit) / g_unit;
        g_screen.layer(g_layer[n].view(g_screen), dots(b), seen);
        if (n == kAskL && s == kBusy) g_screen.line(dots(g_busy_line), g_unit, seen, 0, g_total ? static_cast<double>(g_done) / g_total : 0);
        if (n == kVolL) draw_volume_slider(g_volume_seen * seen);
    }
    if (since >= stage::kDarkFrom + stage::kDarkFor + .05 && !g_game_started && (!pads::g_held || since > 5)) start_the_game();   // (not with a button still down: the game would get it)
}

// ---- Play: the word dissolves, the camera goes in, it gets dark, and behind the dark the game starts
static void leave() {
    g_settings = false, g_list.open = g_tip.open = false, g_hover_id = -1, g_game_started = false, g_play_at = g_now;
    sound_out::g_mixer.begin(), mark("Play");
    if (!g_still && g_behind == kCampsite && !g_screen.card.by_processor) {
        g_screen.motes.anew();
        std::vector<std::array<double, 2>> from = places_in_the_word();
        for (auto &p : from) p = g_screen.fit.console(p[0], p[1]);
        g_screen.motes.burst(*g_screen.world->s, std::move(from));
    }
    if (g_still || g_behind != kCampsite) g_play_at = g_now - stage::kDarkFrom;
    redraw();
}
static void fit_window(int w, int h);
static void close_screen() {   // the graphics card is given back, all of it: the layers' pictures are on it too, and one thing left there keeps the rest
    if (g_loading.thread.joinable()) g_loading.thread.join();
    g_loading.on = g_loading.done = false, g_loading.world.reset();
    for (paint::Layer &l : g_layer) l.forget();
    g_slider.forget(), g_screen.close();
}
static void open_screen() {   // the graphics card, the window's size on it
    wchar_t how[16] = L"";   // (tests) FFX_LAUNCHER_CARD=processor: as if there were no graphics card; none: nor Direct3D
    GetEnvironmentVariableW(L"FFX_LAUNCHER_CARD", how, 16);
    g_plain = !how[0] ? !g_screen.open(g_win, false) && !g_screen.open(g_win, true) : how[0] != L'p' || !g_screen.open(g_win, true);
    if (g_plain) close_screen();
    RECT r{};
    GetClientRect(g_win, &r), fit_window(r.right, r.bottom);
    redraw();
}
static void start_the_game() {   // the picture is black: the card is given back, then the game starts. The sound of the way in goes on for its last seconds, by itself
    g_game_started = true;
    pads::stop();   // (they are the game's now)
    g_screen.show(false);
    g_behind = kNothing, g_behind_seen = 0;
    close_screen(), mark("black, the graphics card is given back");
    campsite::stop();
    sound_out::g_until = static_cast<long long>(GetTickCount64() + static_cast<ULONGLONG>((stage::kGone - (g_now - g_play_at)) * 1000));
    std::thread([] { PostMessageW(g_win, WM_APP + 11, static_cast<WPARAM>(run_game(true)), 0); }).detach();
}
static void come_back() {   // the game did not start, or there is something to say about how it ended
    sound_out::stop(), sound_out::start(), sound_out::g_mixer.back(), pads::start(g_win);
    g_play_at = -1, g_night = 0, g_game_started = false, g_game = nullptr, g_no_world = false;
    ShowWindow(g_win, SW_SHOW), SetForegroundWindow(g_win);
    open_screen(), mark("the window is back");
}
static BOOL CALLBACK its_window(HWND w, LPARAM found) {
    DWORD id = 0;
    GetWindowThreadProcessId(w, &id);
    if (id == GetProcessId(g_game) && IsWindowVisible(w)) return *reinterpret_cast<bool *>(found) = true, FALSE;
    return TRUE;
}
static void watch_the_game() {   // the black window stays until the game's own is there: the desktop is not seen in between
    if (!g_game || !IsWindowVisible(g_win)) return;
    bool there = false;
    EnumWindows(its_window, reinterpret_cast<LPARAM>(&there));
    if (there || GetTickCount64() - g_game_since > 12000) ShowWindow(g_win, SW_HIDE), mark(there ? "the game's window is there, this one goes" : "no window of the game in 12 seconds");
}

// ---- the mouse
static const LayerNo kFromTop[] = {kPopL, kAskL, kVolL, kBackL, kSetL, kPlayL, kHomeL};
static Spot *spot_at(double x, double y) {
    for (const LayerNo n : kFromTop) {
        if (!on_top(n) || (n == kPlayL && g_behind == kLoading)) continue;
        for (auto i = g_spots[n].rbegin(); i != g_spots[n].rend(); ++i) if (i->b.w > 0 && i->b.has(x, y)) return &*i;
        if (n == kVolL && Box{70, 22, 150, 44}.has(x, y) && volume_open()) { static Spot slider{{70, 22, 150, 44}, 3, -5, 1, false, {}, {}}; return &slider; }
        if (n == kPopL && g_list.open) return nullptr;   // (what is under an open list does not answer)
    }
    return nullptr;
}
static void redraw_for(int id) {   // something is pointed at, or not any more
    if (id < 0) return;
    if (id == 1) return;                       // (Play: the card draws that)
    if (id == 2 || id == 3) return;
    if (id < 20) redraw(kHomeL);
    else if (id >= 200 && id < 300) redraw(kAskL);
    else if (id >= 300 && id < 1000) redraw(kPopL);
    else redraw(kSetL);
}
static void point(double x, double y, bool in) {
    if (g_play_at >= 0) return;
    if (g_drag) { g_drag(x); return; }
    if (g_volume_drag) { set_volume((x - 78) / 134, false); return; }
    const Spot *const s = in && g_behind != kLoading ? spot_at(x, y) : nullptr;
    const int id = s ? s->id : -1;
    if (g_list.open && id >= 300 && id < 1000 && g_list.pick != id - 300) g_list.pick = id - 300, redraw(kPopL);
    if (id != g_hover_id) {
        const int was = g_hover_id;
        g_hover_id = id;
        redraw_for(was), redraw_for(id);
        if (id == 1) beep();   // the only one that is heard when it is pointed at
    }
    SetCursor(LoadCursorW(nullptr, id >= 0 && id != 298 ? IDC_HAND : IDC_ARROW));
}
static void no_pad();
static void take_item(int i) {
    if (i < 0 || i >= static_cast<int>(g_list.items.size()) || g_list.items[static_cast<size_t>(i)].head) return;
    const std::function<void()> act = g_list.items[static_cast<size_t>(i)].act;
    g_list.open = g_list.stays;
    if (act) act();
    redraw();
}
static void press(double x, double y) {
    if (g_play_at >= 0 || g_behind == kLoading) return;
    g_keys_used = false, view::no_pad();
    const Shown shown_now = shown();
    if (Spot *const s = spot_at(x, y)) {
        if (s->id == 3) { g_volume_drag = true, SetCapture(g_win), set_volume((x - 78) / 134, false); return; }
        if (g_tip.open && s->id != g_tip.id && s->id != 298) g_tip.open = false, redraw();
        if (s->id != 298 && s->id != 1) beep();
        if (s->id != 298 && !help_id(s->id)) g_focus_id = s->id;
        const std::function<void()> act = s->act;   // (the spots may be made anew by it)
        if (act) act();
        if (g_drag) SetCapture(g_win), g_slider_drag = true, g_drag(x);
        return;
    }
    if (g_list.open || g_tip.open) { beep(), g_list.open = g_tip.open = false, redraw(); return; }   // (a list or a help text is open: this only closes it)
    if (shown_now == kSettings_ && x < panel_x()) beep(), close_settings();                          // beside the settings is the way back
}
static void release() {
    if (g_volume_drag) keep_sound(), beep();
    if (g_slider_drag) save_settings(), beep(), redraw();
    g_volume_drag = g_slider_drag = false, g_drag = nullptr;
}
static void wheel(double x, double y, double notches) {
    if (g_play_at >= 0) return;
    if (Box{12, 12, 212, 64}.has(x, y) && on_top(kVolL)) { set_volume(loudness() > 0 ? g_volume + notches * .05 : std::max(0.0, notches * .05), true); return; }
    if (g_list.open) { g_list.scroll = std::clamp(g_list.scroll - notches * 71, 0.0, g_list.most), redraw(kPopL); return; }
    if (shown() == kSettings_ && g_scroll_most > 0) g_tip.open = false, g_scroll = std::clamp(g_scroll - notches * 85, 0.0, g_scroll_most), redraw(kSetL), redraw(kPopL);
}

// ---- the keys: up and down to the next thing, left and right change it, Enter or space press it, Escape goes back; F1 says what a setting does
static std::vector<Spot *> all_spots() {
    std::vector<Spot *> r;
    for (const LayerNo n : kFromTop) if (on_top(n) && n != kPopL) for (Spot &s : g_spots[n]) if (s.row >= -5) r.push_back(&s);
    return r;
}
static Spot *focused() {
    for (Spot *s : all_spots()) if (s->id == g_focus_id) return s;
    return nullptr;
}
static double middle_y(const Spot &s) { return s.b.y + s.b.h / 2; }
static void focus(Spot *s) {
    if (!s) return;
    g_focus_id = s->id, g_keys_used = true;
    if (shown() == kSettings_ && s->row >= 0 && s->row < 900 && s->id != 130) {   // (scrolled to where it is seen)
        if (s->b.y < body_top() + 8) g_scroll = std::max(0.0, g_scroll - (body_top() + 14 - s->b.y));
        if (s->b.bottom() > body_end() - 6) g_scroll = std::min(g_scroll_most, g_scroll + s->b.bottom() - body_end() + 14);
    }
    redraw();
}
static void move_focus(int dx, int dy) {
    const std::vector<Spot *> all = all_spots();
    if (all.empty()) return;
    Spot *const now = focused();
    if (!now || !g_keys_used) {   // the first of the page: what is chosen there
        Spot *first = now;
        for (Spot *s : all) if (!first && (shown() == kSettings_ ? s->row >= 0 && s->row < 900 : shown() == kHome ? s->id == 1 : true)) first = s;
        focus(first ? first : all[0]);
        return;
    }
    Spot *best = nullptr;
    double least = 1e18;
    for (Spot *s : all) {
        if (s == now) continue;
        const double x = s->b.x + s->b.w / 2 - now->b.x - now->b.w / 2, y = middle_y(*s) - middle_y(*now);
        const double along = dx ? x * dx : y * dy, across = dx ? std::fabs(y) : std::max({0.0, s->b.x - now->b.right(), now->b.x - s->b.right()});
        if (along < 5 || (dx && across > 24)) continue;
        if (const double cost = along + across * (dx ? 8 : .35); cost < least) least = cost, best = s;
    }
    if (best) beep(), focus(best);
}
static bool key(WPARAM k, LPARAM lp) {   // false: not ours
    if (g_play_at >= 0) return true;
    const bool back = k == VK_ESCAPE || k == VK_BACK, take = k == VK_RETURN || k == VK_SPACE;
    if ((lp & 0x40000000) && (back || take || g_capture >= 0)) return true;   // (it is held: what it has just opened is not answered by it, nor closed one after the other. Only the ways go on and on)
    if (g_capture >= 0) {   // a key for the game
        if (k == VK_ESCAPE) g_capture = -1;
        else if (const int sc = sdl_scancode(lp)) assign_key(g_capture, sc), g_capture = -1, beep();
        redraw();
        return true;
    }
    const Shown s = shown();
    if (g_list.open) {
        const int n = static_cast<int>(g_list.items.size());
        const auto go_on = [&](int d) { for (int i = 0; i < n; ++i) { g_list.pick = (g_list.pick + d + n) % n; if (!g_list.items[static_cast<size_t>(g_list.pick)].head) break; } g_list.scroll = -1, beep(), redraw(kPopL); };
        if (k == VK_DOWN) go_on(1);
        else if (k == VK_UP) go_on(-1);
        else if (take) beep(), take_item(g_list.pick);
        else if (back || k == VK_TAB || k == VK_LEFT || k == VK_RIGHT) g_list.open = false, beep(), redraw();
        return true;
    }
    if (g_tip.open && (back || take)) { g_tip.open = false, beep(), redraw(); return true; }
    if (s == kAsk || s == kNotice) {
        std::vector<Spot> &a = g_spots[kAskL];
        size_t at = 0;
        while (at < a.size() && a[at].id != g_hover_id) ++at;
        if (a.empty()) return true;
        if (at == a.size()) at = 0;
        if (k == VK_DOWN || k == VK_TAB) g_hover_id = a[(at + 1) % a.size()].id, beep(), redraw(kAskL);
        else if (k == VK_UP) g_hover_id = a[(at + a.size() - 1) % a.size()].id, beep(), redraw(kAskL);
        else if (take) { const auto act = a[at].act; g_hover_id = -1, beep(), act(); }
        else if (back) {   // the answer that changes nothing, whatever its place
            g_hover_id = -1, beep();
            if (s == kNotice) { const auto act = g_notice.back; g_notice.open = false; if (act) act(); }
            else card_answer(question().back);
            redraw();
        }
        return true;
    }
    if (k == VK_UP || k == VK_DOWN) { move_focus(0, k == VK_UP ? -1 : 1); return true; }
    if (k == VK_LEFT || k == VK_RIGHT) {
        const int d = k == VK_LEFT ? -1 : 1;
        if (Spot *const f = g_keys_used ? focused() : nullptr; f && f->step) {
            const int id = f->id, row = f->row;
            const auto act = f->step;
            beep(), act(d);
            if (f->radio && g_focus_id == id) {   // (the frame goes with what is chosen)
                draw_layer(kSetL);
                for (Spot &e : g_spots[kSetL]) if (e.row == row && e.radio && e.id == id + d) { g_focus_id = e.id; break; }
                redraw();
            }
        } else move_focus(d, 0);
        return true;
    }
    if (s == kSettings_ && (k == VK_TAB || k == VK_PRIOR || k == VK_NEXT)) {   // the next page (Shift + Tab, Page Up: the one before)
        static const int order[] = {0, 2, 1, 5, 3, 4, 6, 7};
        const bool before = k == VK_PRIOR || (k == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000));
        int at = 0;
        while (at < 7 && order[at] != g_tab) ++at;
        beep(), go(order[(at + (before ? 7 : 1)) % 8]);
        return true;
    }
    if (k == VK_TAB) { move_focus((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1, 0); return true; }
    if (k == VK_F1 && s == kSettings_) {
        const Spot *const f = focused();
        const Spot *help = nullptr;
        for (const Spot &e : g_spots[kSetL]) if (help_id(e.id) && f && std::fabs(middle_y(e) - middle_y(*f)) < (help ? std::fabs(middle_y(*help) - middle_y(*f)) : 60)) help = &e;
        if (help) { const auto act = help->act; beep(), act(); }
        return true;
    }
    if (take) {
        Spot *const f = g_keys_used ? focused() : nullptr;
        if (f) { const auto act = f->act; if (f->id != 1) beep(); if (act) act(); g_drag = nullptr; }
        else if (k == VK_RETURN && s == kHome && g_behind != kLoading) press_play();
        return true;
    }
    if (back) {
        if (s == kSettings_) beep(), close_settings();
        else if (s == kBusy) cancel_busy();
        else if (k == VK_ESCAPE) DestroyWindow(g_win);
        return true;
    }
    return false;
}

// ---- the window's size: always the same shape
static void fit_window(int w, int h) {   // the inside of the window, in dots
    if (w < 16 || h < 16) return;
    const double unit = std::min(h / kHigh, w / (kHigh * 16 / 9));
    if (std::fabs(unit - g_unit) > 1e-6 || std::fabs(w / unit - g_wide) > .01) g_unit = unit, g_wide = w / unit, redraw();
    if (!g_plain) g_screen.size(w, h);
    g_once = false;
}
// The size is the launcher's to choose, always 16:9: 1227 x 690 on a screen at 100 %, as much larger as the screen's scaling says, and smaller where that has no room. room: the screen without the taskbar;
// frame: what Windows draws around it
static SIZE good_size(int dpi, SIZE room, SIZE frame) {
    const double h = std::max(200.0, std::min({kHigh * dpi / 96, room.cy * .97 - frame.cy, (room.cx * .97 - frame.cx) * 9 / 16}));
    return {std::lround(h * 16 / 9), std::lround(h)};
}
static void place_window(const RECT *at) {   // as it is right for the screen it is on. at: where Windows wants to have it; none: in the middle
    const HMONITOR on = at ? MonitorFromRect(at, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(g_win, MONITOR_DEFAULTTONEAREST);
    MONITORINFO m{sizeof m, {}, {}, 0};
    if (!GetMonitorInfoW(on, &m)) return;
    const int dpi = static_cast<int>(GetDpiForWindow(g_win));
    RECT f{};
    AdjustWindowRectExForDpi(&f, static_cast<DWORD>(GetWindowLongW(g_win, GWL_STYLE)), FALSE, 0, static_cast<UINT>(dpi));
    const SIZE frame{f.right - f.left, f.bottom - f.top}, room{m.rcWork.right - m.rcWork.left, m.rcWork.bottom - m.rcWork.top};
    SIZE in = good_size(dpi, room, frame);
    if (wchar_t v[16]; GetEnvironmentVariableW(L"FFX_LAUNCHER_SIZE", v, 16)) in.cy = std::clamp(_wtoi(v), 200, 4000), in.cx = std::lround(in.cy * 16.0 / 9);   // (tests: how high the picture is, in dots)
    const int w = in.cx + frame.cx, h = in.cy + frame.cy;
    SetWindowPos(g_win, nullptr, at ? at->left : m.rcWork.left + (room.cx - w) / 2, at ? at->top : m.rcWork.top + (room.cy - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}
static void paint_plain(HDC dc) {   // no graphics card and no Direct3D: the layers over a plain evening
    RECT r{};
    GetClientRect(g_win, &r);
    const int w = std::max(1L, r.right), h = std::max(1L, r.bottom);
    std::vector<unsigned char> p(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) {
        const double v = static_cast<double>(y) / h, a = stage::soft(v / .62), b = stage::soft((v - .60) / .06), k = 1 - .55 * std::clamp((v - .54) / .37, 0.0, 1.0);
        const double c[3] = {(29 + (222 - 29) * a) * (1 - b) + 38 * b, (31 + (137 - 31) * a) * (1 - b) + 28 * b, (42 + (72 - 42) * a) * (1 - b) + 22 * b};
        for (int x = 0; x < w; ++x) for (int e = 0; e < 3; ++e) p[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(2 - e)] = static_cast<unsigned char>(c[e] * k);
    }
    for (const LayerNo n : {kTitleL, kHomeL, kPlayL, kAskL, kVolL, kSetL, kBackL, kPopL}) {
        double seen = 0, aside = 0;
        if (layer_seen(n, seen, aside)) g_layer[n].over(p, w, h, static_cast<int>(std::lround((g_box[n].x + aside) * g_unit)), static_cast<int>(std::lround(g_box[n].y * g_unit)), seen);
    }
    BITMAPINFO i{};
    i.bmiHeader.biSize = sizeof i.bmiHeader, i.bmiHeader.biWidth = w, i.bmiHeader.biHeight = -h, i.bmiHeader.biPlanes = 1, i.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(dc, 0, 0, static_cast<DWORD>(w), static_cast<DWORD>(h), 0, 0, 0, static_cast<UINT>(h), p.data(), &i, DIB_RGB_COLORS);
}

// ---- a controller (pads.inc): its buttons are the keys of the same meaning, so that it can do whatever the keyboard can
static void pad(int b, int kind) {
    if (g_play_at >= 0 || g_game_started) return;
    if (!g_pad_on || kind != g_pad_kind) g_pad_on = true, g_pad_kind = std::clamp(kind, 0, 2), redraw();
    const Shown s = shown();
    if (g_capture >= 0) {   // (a line of the keyboard waits for one of its keys: a pad can only call it off)
        if (b == pads::kBack) key(VK_ESCAPE, 0);
        return;
    }
    switch (b) {
    case pads::kUp: key(VK_UP, 0); break;
    case pads::kDown: key(VK_DOWN, 0); break;
    case pads::kLeft: key(VK_LEFT, 0); break;
    case pads::kRight: key(VK_RIGHT, 0); break;
    case pads::kConfirm:
        if (!g_list.open && !g_tip.open && s != kAsk && s != kNotice && (!g_keys_used || !focused())) move_focus(0, 1);   // (first it shows where it is)
        else key(VK_SPACE, 0);
        break;
    case pads::kBack:   // (on the first page there is nothing to go back to, and a pad does not close the window)
        if (g_list.open || g_tip.open || (s != kHome && s != kNoDisc)) key(VK_ESCAPE, 0);
        break;
    case pads::kPrev: key(VK_PRIOR, 0); break;
    case pads::kNext: key(VK_NEXT, 0); break;
    case pads::kHelp: key(VK_F1, 0); break;
    case pads::kStart: if (s == kHome && !g_list.open && g_behind != kLoading) press_play(); break;
    default: break;
    }
}
// Steam can turn a controller into a keyboard as well (its desktop layout): each press would count twice, and its Escape would close the window. Windows says of a key whether a program sent it. Such a one is
// left out when a button of a pad is down, or is a moment later: Steam can be the quicker one. A key of a real keyboard is never kept waiting or left out
static struct { WPARAM key = 0; LPARAM how = 0; ULONGLONG at = 0; } g_waits;
static bool injected() {
    struct Source { int device, origin; };   // (INPUT_MESSAGE_SOURCE; origin 2: IMO_INJECTED. Windows 8 and later)
    using Ask = BOOL(WINAPI *)(Source *);
    static const Ask ask = reinterpret_cast<Ask>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCurrentInputMessageSource")));
    Source s{};
    return ask && ask(&s) && s.origin == 2;
}
static bool from_pad(WPARAM k, LPARAM lp, bool sent) {   // true: not a key of its own, or not known yet
    if (!sent || !pads::g_there) return false;
    if (!pads::used()) g_waits = {k, lp, GetTickCount64()};
    return true;
}
static void waiting_key() {
    if (!g_waits.key) return;
    if (pads::used()) g_waits.key = 0;
    else if (GetTickCount64() - g_waits.at >= 50) { const auto w = g_waits; g_waits.key = 0, no_pad(), key(w.key, w.how); }
}
static void pads_said() { pads::g_icons = g_set.icons >= 1 && g_set.icons <= 3 ? g_set.icons - 1 : -1, pads::g_nintendo_right = g_set.nintendo; }   // what the settings say of them
static void no_pad() { if (g_pad_on) g_pad_on = false, redraw(); }   // the mouse or the keyboard is used: no signs

// ---- once around: whether there is something to draw, and when
static bool still_changing() {   // without a moving picture: only while something comes or goes
    return g_behind != wanted() || g_behind_seen < 1 || g_loading.on || g_play_at >= 0 || (g_ground > 0 && g_ground < 1) || (g_set_seen > 0 && g_set_seen < 1) || (g_set_way > .002 && shown() == kSettings_) || (g_top_seen < 1 && on_top(kAskL)) || g_pointed > .01 || (g_volume_seen > 0 && g_volume_seen < 1) || g_night > 0;
}
// Whether nothing of the window can be seen. Windows does not say it of a window that is shown this way (DXGI_STATUS_OCCLUDED never comes with a flip-model swap chain), so what lies in front of it is taken
// away from its place on the screens, one window after the other. What could be seen through does not count, nor what it cannot be told of: rather drawn for nothing than standing still in sight
static bool covered() {
    using Get = HRESULT(WINAPI *)(HWND, DWORD, PVOID, DWORD);
    static const Get dwm = [] { const HMODULE d = LoadLibraryW(L"dwmapi.dll"); return d ? reinterpret_cast<Get>(reinterpret_cast<void *>(GetProcAddress(d, "DwmGetWindowAttribute"))) : nullptr; }();
    const auto cloaked = [](HWND w) { DWORD c = 0; return dwm && SUCCEEDED(dwm(w, 14, &c, sizeof c)) && c; };   // (on another virtual desktop, or put to sleep)
    if (cloaked(g_win)) return true;
    if (const HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS)) CloseDesktop(d);
    else return true;   // (the PC is locked)
    struct Region { HRGN r = CreateRectRgn(0, 0, 0, 0); ~Region() { DeleteObject(r); } } left, part, shape;
    RECT in{};
    GetClientRect(g_win, &in), MapWindowPoints(g_win, nullptr, reinterpret_cast<POINT *>(&in), 2);
    struct Place { RECT in; HRGN left, part; } place{in, left.r, part.r};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT m, LPARAM p) -> BOOL {
        const Place &e = *reinterpret_cast<const Place *>(p);
        if (RECT both; IntersectRect(&both, m, &e.in)) SetRectRgn(e.part, both.left, both.top, both.right, both.bottom), CombineRgn(e.left, e.left, e.part, RGN_OR);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&place));
    int guard = 0;
    for (HWND w = GetWindow(g_win, GW_HWNDPREV); w && guard < 3000; w = GetWindow(w, GW_HWNDPREV), ++guard) {
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        const LONG_PTR how = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (how & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | 0x00200000)) continue;   // (WS_EX_NOREDIRECTIONBITMAP: it may be see-through in places)
        if (how & WS_EX_LAYERED) {
            COLORREF key = 0;
            BYTE much = 0;
            DWORD what = 0;
            if (!GetLayeredWindowAttributes(w, &key, &much, &what) || (what & LWA_COLORKEY) || ((what & LWA_ALPHA) && much < 255)) continue;
        }
        if (cloaked(w) || GetWindowRgn(w, shape.r) != ERROR) continue;
        RECT r{};
        if (!dwm || FAILED(dwm(w, 9, &r, sizeof r))) GetWindowRect(w, &r);   // (its frame without the shadow around it)
        SetRectRgn(part.r, r.left, r.top, r.right, r.bottom);
        if (CombineRgn(left.r, left.r, part.r, RGN_DIFF) == NULLREGION) return true;
    }
    return false;
}
static void turn() {   // from the loop of messages
    static LARGE_INTEGER frequency{}, last{}, counted{};
    static double due = 0;
    static int count = 0;
    static bool hidden = false;
    static ULONGLONG looked = 0;
    if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency), QueryPerformanceCounter(&last), counted = last;
    pads_said(), waiting_key();
    if (g_game_started) { watch_the_game(), MsgWaitForMultipleObjects(0, nullptr, FALSE, 60, QS_ALLINPUT); return; }
    const bool away = IsIconic(g_win) || !IsWindowVisible(g_win);
    sound_out::g_on = !away && loudness() > 0 && g_screen.is_open();
    if (away) { QueryPerformanceCounter(&last), MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT); return; }
    // behind other windows nothing is drawn, but the time goes on for what is heard, and when it is seen again. (What comes, goes or loads is finished first, and Play always is: the game's own window will cover this one)
    if (g_plain || g_play_at >= 0 || g_loading.on || g_behind != wanted() || g_behind_seen < 1 || g_drag || g_volume_drag) looked = 0, hidden = false;
    else if (GetTickCount64() - looked > (hidden ? 100 : 250)) {
        const bool was = hidden;
        looked = GetTickCount64(), hidden = covered();
        if (was != hidden) mark(hidden ? "covered: it rests" : "to be seen again");
    }
    if (hidden) {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        const double dt = static_cast<double>(t.QuadPart - last.QuadPart) / static_cast<double>(frequency.QuadPart);
        last = t, g_now += dt;
        if (g_behind == kCampsite && !g_still && !g_screen.card.by_processor && !g_held) g_picture += dt * rate(), g_burn += dt;
        sound_out::g_rate = rate(), sound_out::g_mixer.tell(g_picture, g_burn, g_behind == kCampsite);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT);
        return;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double t = static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart), dt = std::min(.1, static_cast<double>(now.QuadPart - last.QuadPart) / static_cast<double>(frequency.QuadPart));
    bool drawn = false;
    for (const paint::Layer &l : g_layer) drawn = drawn || l.old;
    const bool moving = !g_plain && !g_screen.card.by_processor && !g_still;
    if (!moving && !drawn && !g_dirty && !still_changing()) { last = now, MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT); return; }
    // as many pictures as the screen shows, at most 120; the game's own number when "Original" is chosen; 30 while the PC is busy with a build
    const double most = g_mode == kPreparing ? 30 : !g_set.fps60 && g_behind == kCampsite && g_play_at < 0 && !g_drag && g_set_seen <= 0 ? rate() : 125;
    if (t < due - .0015) { MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(std::clamp((due - t) * 1000, 1.0, 40.0)), QS_ALLINPUT); return; }
    due = std::max(due + 1 / most, t - 1 / most), last = now, g_dirty = false;
    frame(dt);
    if (g_first_ms < 0) g_first_ms = static_cast<long long>(GetTickCount64() - g_began), mark("the first picture");
    if (!g_plain && !g_game_started) {
        if (!g_screen.show(true)) {
            if (g_screen.lost()) {   // the card was reset, or its driver changed: all of it again
                g_behind = kNothing, g_behind_seen = 0, close_screen(), Sleep(300), open_screen();
            }
        }
        if (g_mode != kPreparing) g_screen.easier();   // (what the card does for the HD pictures is not the campsite's fault)
    }
    ++count;
    if (const double s = static_cast<double>(now.QuadPart - counted.QuadPart) / static_cast<double>(frequency.QuadPart); s > .5) {
        const int fps = static_cast<int>(std::lround(count / s));
        if (fps != g_shown_fps) g_shown_fps = fps, g_layer[kFpsL].old = g_set.fps;
        count = 0, counted = now;
    }
}
}  // namespace view
