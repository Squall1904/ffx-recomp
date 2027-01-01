// view.inc: what the launcher's window shows and what can be pressed in it. Over the campsite (scene.inc): the title, Play, three links and the volume; the settings in a panel at the right, in pages; a question, the
// progress of a preparation or a message where there is one. The settings are the rows of all_rows (launcher.cpp): a new Row shows up here by itself, on the page of its tab. Everything has one look and no boxes:
// words, a thin line between two rows, amber for what is chosen.
namespace view {
using paint::Box;
using paint::Colour;
using paint::Style;
using paint::rgb;
using paint::with;
using paint::words;
constexpr Colour kInk = rgb(244, 234, 219), kQuiet = rgb(169, 154, 133), kSoft = rgb(217, 202, 181), kAmber = rgb(240, 160, 48), kPanel = rgb(21, 16, 12, .94), kTip = rgb(43, 34, 26, .996), kRule = rgb(244, 234, 219, .16),
                 kLine = rgb(109, 96, 81), kFaint = rgb(125, 112, 97), kBad = rgb(255, 146, 108), kFine = rgb(168, 206, 150), kDark = rgb(32, 21, 10), kChosen = rgb(247, 185, 87), kLit = rgb(70, 55, 42), kLetters = rgb(253, 238, 216);
constexpr double kHigh = 690;           // the window's height in the drawing's units
static double g_ground_x = .4, g_ground_y = .6;   // where what is written over the picture begins (draw_ask), as parts of the window
static double g_wide = 1226.67, g_unit = 1;   // its width; dots for a unit

// ---- the state
enum LayerNo { kTitleL, kHomeL, kSetL, kBackL, kVolL, kPlayL, kAskL, kPopL, kFpsL, kLayers };
static paint::Layer g_layer[kLayers];
static Box g_box[kLayers];                    // where each is
struct Spot { Box b; int id; int row, col; bool radio; std::function<void()> act; std::function<void(int)> step; };   // something to press; row, col: where the keys find it; step: what left and right do
static std::vector<Spot> g_spots[kLayers];
static int g_hover_id = -1, g_focus_id = -1;
static bool g_keys_used = false;              // the frame around what the keys are at: only once they are used
static bool g_settings = false;               // the settings are open
static double g_scroll = 0, g_scroll_most = 0;
static bool g_redo = false, g_list_icons = false;
static Box g_busy_line, g_tip_box;
static double g_volume = .4;                  // the launcher's own sound, not the game's (launcher.ini "sound")
static bool g_sound = true, g_volume_drag = false, g_slider_drag = false;
static std::function<void(double)> g_drag;    // a slider that is held
struct Item { std::wstring text, more; bool head = false, chosen = false; std::function<void()> act; std::function<void()> glyphs; };
struct List { bool open = false, up = false; int from_id = -1, pick = -1; Box at; std::vector<Item> items; double scroll = 0, most = 0; bool stays = false; } static g_list;
struct Tip { bool open = false; int id = -1; Box row; SideInfo side; std::vector<std::wstring> own; int compare = -1; } static g_tip;
struct Notice { bool open = false, bad = true; std::wstring title, text; std::vector<std::pair<std::wstring, std::function<void()>>> answers; std::function<void()> back; } static g_notice;   // back: what Escape does
static double g_play_at = -1;                 // when Play was pressed (seconds of g_now), -1: it was not
static double g_now = 0;
static int g_shown_fps = 0;
static bool g_disc_missing = false;           // there is no disc to play
static std::wstring g_other_discs;            // the images in games\ffx that are something else

static void redraw() { for (paint::Layer &l : g_layer) l.old = true; }
static void redraw(LayerNo n) { g_layer[n].old = true; }
static void beep() { sound_out::g_mixer.beep(); }
static double loudness() { return g_sound ? g_volume : 0; }
static void keep_sound() {
    sound_out::g_mixer.volume(loudness());
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "sound", "sound = " + std::to_string(static_cast<int>(std::lround(g_volume * 100))) + (g_sound ? " on" : " off")));
}
static void read_sound() {
    std::string v;
    int n = 40;
    if (ini_get_raw(read_text(launcher_ini()), "sound", v) && std::sscanf(v.c_str(), "%d", &n) == 1) g_volume = std::clamp(n, 0, 100) / 100.0, g_sound = v.find("off") == std::string::npos;
    sound_out::g_mixer.volume(loudness());
}
static void set_volume(double v, bool keep) {
    v = std::clamp(v, 0.0, 1.0);
    if (v > .004) g_volume = v;
    g_sound = v > .004;
    if (keep) keep_sound();
    else sound_out::g_mixer.volume(loudness());
    redraw(kVolL);
}

static void mark(const std::string &what);   // (tests: view_run.inc)
enum Shown { kHome, kSettings_, kAsk, kBusy, kNoDisc, kNotice };
static Shown shown() {
    return g_notice.open ? kNotice : g_mode == kPreparing ? kBusy : g_card_ask ? kAsk : g_settings ? kSettings_ : g_disc_missing ? kNoDisc : kHome;
}
static bool on_top(LayerNo n) {   // whether the layer is on the window now, and answers
    const Shown s = shown();
    switch (n) {
    case kTitleL: return s == kHome || s == kNoDisc || s == kBusy;
    case kHomeL: return s == kHome || s == kNoDisc;
    case kPlayL: return s == kHome;
    case kSetL: case kBackL: return s == kSettings_;
    case kVolL: return s != kAsk && s != kNotice;
    case kAskL: return s == kAsk || s == kBusy || s == kNotice || s == kNoDisc;
    case kPopL: return (g_list.open || g_tip.open) && (s == kSettings_ || s == kHome || s == kNoDisc);
    default: return false;
    }
}
static void tell_user(const std::wstring &title, const std::wstring &text, bool bad = true, std::vector<std::pair<std::wstring, std::function<void()>>> answers = {}, std::function<void()> back = {}) {   // a message, in the window. back: what Escape does; not given: the only answer there is, and nothing with more of them
    g_notice = {true, bad, title, text, std::move(answers), std::move(back)};
    if (g_notice.answers.empty()) g_notice.answers.push_back({T(L"OK", L"OK"), [] {}});
    mark("said: " + to_utf8(title + L" | " + text));
    if (!g_notice.back && g_notice.answers.size() == 1) g_notice.back = g_notice.answers[0].second;
    g_list.open = g_tip.open = false, g_focus_id = -1;
    redraw();
}

// One button of a pad: k 0 at the top, 1 at the right, 2 at the bottom, 3 at the left; layout 0 PlayStation, 1 Xbox, 2 Nintendo
static void pad_face(paint::Layer &l, double cx, double cy, double d, int layout, int k) {
    using paint::rgb;
    static const paint::Colour ps[4] = {rgb(64, 226, 160), rgb(255, 102, 102), rgb(124, 178, 232), rgb(255, 105, 248)}, xb[4] = {rgb(242, 194, 27), rgb(225, 55, 47), rgb(96, 190, 43), rgb(47, 127, 214)};
    static const wchar_t *const letters[2][4] = {{L"Y", L"B", L"A", L"X"}, {L"X", L"A", L"B", L"Y"}};
    const double line = d * .13, s = d * .27;
    l.circle(cx, cy, d / 2, rgb(24, 26, 31)), l.circle(cx, cy, d / 2, rgb(110, 116, 128), std::max(1.0, d / 18));
    if (layout) {
        const paint::Words &w = paint::words(letters[layout - 1][k], {d * .66, 0, true});
        l.put(w, cx - w.w / 2, cy - w.h / 2, layout == 2 ? rgb(236, 238, 242) : xb[k]);
    } else if (k == 0) l.line(cx, cy - s * 1.05, cx - s, cy + s * .7, ps[0], line), l.line(cx - s, cy + s * .7, cx + s, cy + s * .7, ps[0], line), l.line(cx + s, cy + s * .7, cx, cy - s * 1.05, ps[0], line);
    else if (k == 1) l.circle(cx, cy, s, ps[1], line);
    else if (k == 2) l.line(cx - s, cy - s, cx + s, cy + s, ps[2], line), l.line(cx + s, cy - s, cx - s, cy + s, ps[2], line);
    else l.frame({cx - s * .85 - line / 2, cy - s * .85 - line / 2, s * 1.7 + line, s * 1.7 + line}, ps[3], line);
}
// list. layout: 0 PlayStation, 1 Xbox, 2 Nintendo, 3 the keyboard (a small one).
static void pad_glyphs(paint::Layer &l, double right, double cy, double d, int layout) {
    using paint::rgb;
    if (layout == 3) {
        const double w = d * 2.0, h = d * 1.1, x = right - w, y = cy - h / 2, k = w / 12.5;
        l.round({x, y, w, h}, d * .18, rgb(24, 26, 31)), l.frame({x, y, w, h}, rgb(150, 156, 168), 1);
        for (int r = 0; r < 2; ++r) for (int c = 0; c < 6; ++c) l.fill({x + k * (1.05 + c * 1.82), y + h * (.2 + .24 * r), k * 1.2, h * .14}, rgb(236, 238, 242));
        l.fill({x + k * 3.2, y + h * .68, k * 6.2, h * .14}, rgb(236, 238, 242));
        return;
    }
    const double gap = d * .25;
    double x = right - 4 * d - 3 * gap;
    for (int k = 0; k < 4; ++k, x += d + gap) {
        pad_face(l, x + d / 2, cy, d, layout, k);
    }
}

// What a pad's button does here, with the button's own sign: what is on the pad in the hand, or what the setting "Button icons" says; "Nintendo layout" as in the game
static bool g_pad_on = false;    // a pad was used last: only then are its signs shown
static int g_pad_kind = pads::kXbox;
static void pad_sign(paint::Layer &l, double cx, double cy, double d, int what) {
    using paint::rgb;
    const int icons = pads::g_icons, kind = icons < 0 ? g_pad_kind : icons;
    const bool right = kind == pads::kNintendo && pads::g_nintendo_right;
    if (what == pads::kConfirm || what == pads::kBack || what == pads::kHelp) { pad_face(l, cx, cy, d, kind, what == pads::kHelp ? 0 : (what == pads::kConfirm) == right ? 1 : 2); return; }
    const double w = d * 1.55, h = d * .86;
    l.round({cx - w / 2, cy - h / 2, w, h}, h * .42, rgb(24, 26, 31)), l.frame({cx - w / 2, cy - h / 2, w, h}, rgb(110, 116, 128), std::max(1.0, d / 18));
    const paint::Colour ink = rgb(236, 238, 242);
    if (what == pads::kStart) {
        if (kind == pads::kNintendo) l.line(cx - d * .2, cy, cx + d * .2, cy, ink, d * .1), l.line(cx, cy - d * .2, cx, cy + d * .2, ink, d * .1);
        else for (int i = -1; i < 2; ++i) l.line(cx - d * .24, cy + i * d * .17, cx + d * .24, cy + i * d * .17, ink, d * .08);
        return;
    }
    static const wchar_t *const names[3][2] = {{L"L1", L"R1"}, {L"LB", L"RB"}, {L"L", L"R"}};
    const paint::Words &t = paint::words(names[kind][what == pads::kNext], {d * .58, 0, true});
    l.put(t, cx - t.w / 2, cy - t.h / 2, ink);
}

// ---- drawing what is on every page
struct Pen {
    paint::Layer &l;
    LayerNo no;
    std::vector<Spot> &spots;
    explicit Pen(LayerNo n) : l(g_layer[n]), no(n), spots(g_spots[n]) { spots.clear(); }
    double text(const std::wstring &s, double x, double y, const Style &t, const Colour &c, double width = 0) { const auto &w = words(s, t, width); l.put(w, x, y, c); return width > 0 ? std::min(w.w, width) : w.w; }
    double wrapped(const std::wstring &s, double x, double y, double width, const Style &t, const Colour &c) { const auto &w = words(s, t, width, true); l.put(w, x, y, c); return w.h; }
    void middle(const std::wstring &s, double x, double cy, const Style &t, const Colour &c, double width = 0) { const auto &w = words(s, t, width); l.put(w, x, cy - w.h / 2, c); }
    void spot(Spot s) {
        if (g_keys_used && g_focus_id == s.id && s.id != 1) l.frame({s.b.x - 7, s.b.y - 7, s.b.w + 14, s.b.h + 14}, kAmber, 2);
        spots.push_back(std::move(s));
    }
    // a word that can be pressed, with the line of what is chosen under it. Returns its width
    double word(const std::wstring &s, double x, double cy, int id, int row, int col, bool on, bool can, std::function<void()> act, std::function<void(int)> step = {}, const Colour *own = nullptr, double size = 20, double width = 0) {
        const Style t{size};
        const double w = std::ceil(std::min(words(s, t, width).w, width > 0 ? width : 1e9)), h = size * 1.24;
        const bool hot = g_hover_id == id && can;
        middle(s, x, cy, t, !can ? kFaint : own ? *own : on || hot ? kInk : kQuiet, width);
        if (on) l.fill({x, cy + h / 2 + 1.4, w, 2}, can ? kAmber : kLine);
        if (can) spot({{x, cy - h / 2 - 3, w, h + 7}, id, row, col, true, std::move(act), std::move(step)});
        return w;
    }
    double action(const std::wstring &s, double x, double cy, int id, int row, int col, std::function<void()> act, bool can = true, double size = 20, const Colour *own = nullptr) {   // something to do
        const Style t{size};
        const double w = words(s, t).w, h = size * 1.24;
        const bool hot = g_hover_id == id && can;
        middle(s, x, cy, t, !can ? kFaint : own ? *own : kInk);
        l.fill({x, cy + h / 2 + 1.4, w, 1.5}, hot ? kAmber : can ? kLine : kRule);
        if (can) spot({{x, cy - h / 2 - 3, w, h + 8}, id, row, col, false, std::move(act), {}});
        return w;
    }
    void tick(double x, double y, double size, const Colour &c) {
        static const auto g = paint::outline("M2.5 8.5 6.3 12.2 13.5 4", false);
        l.shape(g, x, y, size / 16, c, 2.4);
    }
    double check(const std::wstring &s, double x, double cy, int id, int row, int col, bool on, std::function<void()> act) {
        const double w = 31 + words(s, {20}).w;
        if (on) l.fill({x, cy - 10, 20, 20}, kAmber), tick(x + 3, cy - 7, 14, kDark);
        else l.frame({x, cy - 10, 20, 20}, g_hover_id == id ? kInk : kQuiet, 1.5);
        middle(s, x + 31, cy, {20}, kInk);
        spot({{x, cy - 14, w, 28}, id, row, col, false, std::move(act), {}});
        return w;
    }
    void arrow(double x, double cy, const Colour &c) {
        static const auto g = paint::outline("M1.5 1.5 6.5 6.8 11.5 1.5", false);
        l.shape(g, x, cy - 4.5, 1, c, 1.8);
    }
    void field(const Box &b, const std::wstring &s, const std::wstring &more, int id, int row, bool can, std::function<void()> act, std::function<void(int)> step, bool points = true) {   // its choices are in a list
        const bool hot = can && (g_hover_id == id || (g_list.open && g_list.from_id == id));
        const double cy = b.y + b.h / 2 - 1, room = b.w - 25, side = more.empty() ? 0 : std::min(words(more, {17}).w, room * .5);
        middle(s, b.x, cy, {20}, can ? kInk : kFaint, room - side - (side > 0 ? 12 : 0));
        if (side > 0) middle(more, b.x + room - side, cy + 1, {17}, can ? kQuiet : kFaint, side + 1);
        if (can && points) arrow(b.right() - 13, cy + 1, kInk);
        l.fill({b.x, b.bottom() - 1.5, b.w, 1.5}, hot ? kAmber : can ? kLine : rgb(64, 55, 46));
        if (can) spot({b, id, row, 0, false, std::move(act), std::move(step)});
    }
    double help(double x, double cy, int id, std::function<void()> act) {
        if (g_pad_on && g_keys_used && g_focus_id >= 10000 && (g_focus_id - 10000) / 40 == id - 5000) {   // (the row in use: the button that opens it)
            pad_sign(l, x + 11.5, cy, 23, pads::kHelp), spots.push_back({{x - 4, cy - 15, 31, 30}, id, -9, 0, false, std::move(act), {}});
            return 33;
        }
        const bool on = g_hover_id == id || (g_tip.open && g_tip.id == id);
        l.circle(x + 11.5, cy, 10.8, on ? kAmber : kQuiet, 1.5);
        const auto &w = words(L"?", {15});
        l.put(w, x + 11.5 - w.w / 2, cy - w.h / 2, on ? kInk : kSoft);
        spots.push_back({{x - 4, cy - 15, 31, 30}, id, -9, 0, false, std::move(act), {}});   // (the keys come to it with the row's own F1)
        return 33;
    }
    void slider(const Box &b, double v, int id, int row, std::function<void(double)> to, std::function<void(int)> step) {
        const double y = b.y + b.h / 2;
        l.fill({b.x, y - 1.5, b.w, 3}, with(kInk, .45)), l.fill({b.x, y - 1.5, b.w * v, 3}, kAmber), l.fill({b.x + b.w * v - 4.5, y - 9.5, 9, 19}, kInk);
        spot({b, id, row, 0, false, [b, to] { g_drag = [b, to](double x) { to(std::clamp((x - b.x) / b.w, 0.0, 1.0)); }; }, std::move(step)});
    }
};

// ---- the pages
static bool in_picture(int tab) { return tab == 2 || tab == 1 || tab == 5; }
static const wchar_t *page_word(int tab) {   // the large word at the top; the Picture page has three
    switch (tab) {
    case 1: return T(L"Look", L"Aspeto");
    case 3: return T(L"Controls", L"Controlos");
    default: return tab_name(tab);
    }
}
static void go(int tab) {   // to a page
    g_tab = tab, g_focus = 0, g_scroll = 0, g_list.open = g_tip.open = false, g_confirm_compile = g_confirm_keys = false, g_capture = -1, g_key_msg.clear();
    if (tab == 7) read_mods();
    if (tab == 6) have_discs_again();
    redraw();
}
static void open_settings(int tab) { g_settings = true, g_focus_id = -1, go(tab); }
static void close_settings() { g_settings = false, g_list.open = g_tip.open = false, g_capture = -1, g_focus_id = -1, redraw(); }
constexpr int kLabel = 180;
static double panel_x() { return std::min(g_wide * .25, g_wide - 760); }

// What is said about a row under its value (it was in a line under its name)
static std::wstring under_of(const Row &r);
static std::wstring list_more(const Row &r, int k) {   // the quiet word at a choice's right: what it asks of the graphics card, or which disc it is
#ifdef FFX_PAL
    if (r.texts) {
        const int kind = std::min(k, kInternational);
        return (kind == disc_now() || have_kind(kind) ? std::wstring() : std::wstring(T(L"missing: ", L"falta: "))) + kSerials[kind];
    }
#endif
    if (!has_weight(r) || (r.preset && k == kPresetCustom)) return {};
    const int w = weight_of(r, k);
    return w > 0 ? std::wstring(T(L"effort: ", L"esforço: ")) + lower(cost_word(w)) : std::wstring();
}
static void show_list(int id, const Box &at, std::vector<Item> items, bool stays = false) {
    g_tip.open = false;
    if (g_list.open && g_list.from_id == id && !stays) { g_list.open = false, redraw(); return; }
    const double scroll = g_list.open && g_list.from_id == id ? g_list.scroll : -1;
    const int pick = g_list.open && g_list.from_id == id ? g_list.pick : -1;
    g_list = {};
    g_list.open = true, g_list.from_id = id, g_list.at = at, g_list.items = std::move(items), g_list.stays = stays, g_list.pick = pick;
    for (size_t i = 0; i < g_list.items.size() && g_list.pick < 0; ++i) if (g_list.items[i].chosen) g_list.pick = static_cast<int>(i);
    g_list.scroll = scroll;   // (-1: to the one that is chosen, draw_pop)
    redraw();
}
static void show_tip(int id, const Box &row, const Row *r, std::vector<std::wstring> own = {}) {
    g_list.open = false;
    if (g_tip.open && g_tip.id == id) { g_tip.open = false, redraw(); return; }
    g_tip = {};
    g_tip.open = true, g_tip.id = id, g_tip.row = row, g_tip.own = std::move(own);
    if (r) info_for(r), g_tip.side = g_side, g_tip.compare = compare::set_of_row(*r);
    compare::shows(g_tip.compare);
    if (g_tip.compare >= 0) compare::start();
    redraw();
}

struct Page {   // a page as it is drawn: where the next row goes
    Pen &p;
    double x, y, w;
    int row = 0;
    double label = kLabel;
    void rule() { p.l.fill({x, y, w, 1}, kRule); }
    // The beginning of a row: its line, its name, the question mark. Returns the middle of its first line; `high`: how high what is in it is
    double begin(const std::wstring &name, double high, bool changed, bool quiet, std::function<void(const Box &)> help, const std::wstring &under = {}) {
        rule();
        const Style t{20, 24};
        const double room = label - 20 - (help ? 33 : 0);
        const auto &n = words(name, t, room, true);
        const double least = std::max(57.0, n.h + 22), under_h = under.empty() ? 0 : words(under, {16, 20}, w - label, true).h;
        const double all = std::max(least, high + under_h + (under_h > 0 ? 14 : 0));
        const double cy = y + (under_h > 0 ? std::max(28.5, (all - under_h) / 2 - 1) : all / 2);
        const double name_y = n.lines > 1 ? y + (all - n.h) / 2 : cy - n.h / 2;
        p.l.put(n, x, name_y, quiet ? kFaint : kInk);
        if (changed) p.l.circle(x - 13, name_y + 12.5, 3, kAmber);
        if (help) { const Box b{x, y, w, all}; const double end = n.lines > 1 ? std::min(room, n.w) : n.w; p.help(x + end + 10, n.lines > 1 ? name_y + n.h - 12 : cy, 5000 + row, [help, b] { help(b); }); }
        if (under_h > 0) p.wrapped(under, x + label, y + all - under_h - 9, w - label, {16, 20}, kQuiet);
        y += all;
        return cy;
    }
};
static bool help_id(int id) { return id >= 5000 && id < 10000; }   // (the question mark of a row)
static int id_of(int row, int col) { return 10000 + row * 40 + col; }
static void change_value(int i, int k) { choose_row(i, k), redraw(); }

// A row of all_rows, as its kind asks for
static void a_row(Page &g, const Row &r, int i) {
    Pen &p = g.p;
    const int n = g.row;
    const bool changed = row_changed(r);
    const auto help = [r, n](const Box &b) { show_tip(5000 + n, b, &r); };
    const double left = g.x + g.label, room = g.w - g.label;
    const bool idle = (r.mod && !g_set.mods)
#ifdef FFX_PAL
                      || (r.toggle == &g_set.bonus_en && !g_set.voices)
#endif
        ;   // (it does nothing until another option is on)
    const std::wstring under = under_of(r);
    if (r.controls) return;   // (the keys are on the page themselves)
    if (r.toggle) {
        const double cy = g.begin(r.label, 40, changed, idle, help, under);
        const auto turn = [i](int) { step(i, 1), redraw(); };
        double x = left;   // (right of the two words is room for an action that belongs to the switch: p.action(..., x + 20, cy, id_of(n, 2), n, 2, ...))
        for (int k = 0; k < 2; ++k) x += p.word(k ? T(L"Off", L"Desligado") : T(L"On", L"Ligado"), x, cy, id_of(n, k), n, k, *r.toggle == !k, !idle || r.mod, [i, k, r] { if (*r.toggle != !k) step(i, 1), redraw(); }, turn) + 25;
    } else if (r.cheats) {
        const double high = kCheatCount * 32 + 14;
        const double top = g.y, cy = g.begin(r.label, high, changed, false, help, under);
        (void)cy;
        for (int k = 0; k < kCheatCount; ++k) p.check(T(kCheats[k].en, kCheats[k].pt), left, top + 7 + 16 + k * 32, id_of(n, k), n * 10 + k, 0, (g_set.cheats >> k) & 1, [k] { g_set.cheats ^= 1 << k, save_settings(), redraw(); });
    } else if (r.value == &g_set.volume) {
        const double cy = g.begin(r.label, 40, changed, false, help, under);
        p.slider({left, cy - 20, 330, 40}, g_set.volume / 10.0, id_of(n, 0), n, [](double v) { const int to = static_cast<int>(std::lround(v * 10)); if (to != g_set.volume) g_set.volume = to, redraw(kSetL); }, [](int d) { g_set.volume = std::clamp(g_set.volume + d, 0, 10), save_settings(), redraw(); });
        p.middle(std::to_wstring(g_set.volume * 10) + L" %", left + 348, cy, {18}, kQuiet);
    } else if (r.button()) {
        const double cy = g.begin(r.label, 40, false, false, help, under);
        const bool done = r.mods_folder ? false : r.copy ? voices_whole() : r.films ? films_all_made() : r.scenery ? scenery_all_made() : false;
        if (done && r.copy) p.middle(r.values[0], left, cy, {20}, kQuiet);
        else p.action(r.values[0], left, cy, id_of(n, 0), n, 0, [i] { step(i, 1), redraw(); });
    } else {
        int current = -1;
        const std::vector<std::wstring> all = choices(r, current);
        const bool list = r.folder || r.texts || r.value == &g_set.icons || r.preset;
        double wide = 0;
        for (const std::wstring &c : all) wide += words(c, {20}).w + 25;
        if (!list && all.size() <= 4 && wide - 25 <= room) {
            const double cy = g.begin(r.label, 40, changed, false, help, under);
            double x = left;
            for (size_t k = 0; k < all.size(); ++k) x += p.word(all[k], x, cy, id_of(n, static_cast<int>(k)), n, static_cast<int>(k), static_cast<int>(k) == current, true, [i, k] { change_value(i, static_cast<int>(k)); }, [i](int d) { step(i, d), redraw(); }) + 25;
            return;
        }
        const double cy = g.begin(r.label, under.empty() ? 40 : 49, changed, false, help, under);   // (what is said below stays clear of the field's line)
        const Box b{left, cy - 20, std::min(room, 430.0), 40};
        const int now = r.folder ? 0 : std::max(0, current);
        const std::wstring face = r.folder ? std::wstring(r.values[0]) : now < static_cast<int>(all.size()) ? all[static_cast<size_t>(now)] : std::wstring();
        const int id = id_of(n, 0);
        const auto open = [=] {
            std::vector<Item> items;
            for (size_t k = 0; k < all.size(); ++k) {
                Item e{all[k], list_more(r, static_cast<int>(k)), false, static_cast<int>(k) == current, [i, k] { change_value(i, static_cast<int>(k)); }, {}};
                items.push_back(std::move(e));
            }
            g_list_icons = r.value == &g_set.icons;
            show_list(id, b, std::move(items));
        };
        p.field(b, face, r.folder ? std::wstring() : list_more(r, now), id, n, true, open, [i](int d) { step(i, d), redraw(); });
        if (r.value == &g_set.icons && now > 0) pad_glyphs(p.l, b.right() - 26, cy, 19, now - 1);
    }
}

static bool program_there() { static Kept<bool> k; return k.get([] { return program_built(); }); }   // (for what is drawn)

// ---- the first page of Picture: how the game is on the screen
struct Shape { const wchar_t *name; int shape; std::vector<std::pair<int, int>> sizes; };
static const std::vector<Shape> &shapes() {
    static const std::vector<Shape> s = {{L"16:9", 1, {{3840, 2160}, {3200, 1800}, {2560, 1440}, {1920, 1080}, {1600, 900}, {1280, 720}}},
                                         {L"16:10", 2, {{3840, 2400}, {2560, 1600}, {1920, 1200}, {1680, 1050}, {1280, 800}}},
                                         {L"4:3", 0, {{2880, 2160}, {1920, 1440}, {1600, 1200}, {1440, 1080}, {1280, 960}, {1024, 768}, {640, 480}}}};
    return s;
}
static std::wstring size_text(int w, int h) { return std::to_wstring(w) + L" \u00d7 " + std::to_wstring(h); }
static std::pair<int, int> own_screen() {
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    return EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) ? std::pair{static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight)} : std::pair{0, 0};
}
static int g_res_before = -1, g_res_raised = 0;   // the internal resolution before a size of the picture raised it, and what it was raised to
static void keep_raised(int before) {   // written down (launcher.ini "scale_raised": the one before, and what it was raised to), so that it can go back after a restart too
    g_res_before = before;
    const std::string l = read_text(launcher_ini());
    if (std::string v; before >= 0 || ini_get(l, "scale_raised", v)) write_text(launcher_ini(), ini_set(l, "scale_raised", "scale_raised = " + (before < 0 ? std::string("no") : std::to_string(before) + " " + std::to_string(g_res_raised))));
}
static void read_raised() {
    std::string v;
    int before = -1, to = 0;
    if (ini_get_raw(read_text(launcher_ini()), "scale_raised", v) && std::sscanf(v.c_str(), "%d %d", &before, &to) == 2 && before >= 0 && before < to && to <= kScaleCount) g_res_before = before, g_res_raised = to;
}
static bool res_raised() { return g_res_before >= 0 && g_set.res == g_res_raised; }   // (chosen by hand since then: it is the player's)
static void take_size(int w, int h, int shape) {   // the Resolution: the picture's shape goes with it. The game draws at least as many lines as it has: what is chosen for that is raised where it is less, never lowered, and it is said
    if (res_raised()) g_set.res = g_res_before;
    int before = -1;
    g_set.size_w = w, g_set.size_h = h, g_set.shape = shape;
    int need = 1;
    while (need < kScaleCount && kScales[need - 1] * 416 < h) ++need;
    if (h && scale_index() + 1 < need) before = g_set.res, g_set.res = g_res_raised = need;
    save_settings(), keep_raised(before), redraw();
}
static void take_mode(bool full) {   // the window's size, and what it raised, count in a window only; they are there again when it is one again
    g_set.fullscreen = full;
    if (full && res_raised()) g_set.res = g_res_before, keep_raised(-1);
    if (!full && g_set.size_w)
        for (const Shape &s : shapes()) for (const auto &[w, h] : s.sizes) if (w == g_set.size_w && h == g_set.size_h) { take_size(w, h, s.shape); return; }
    save_settings(), redraw();
}
static void display_page(Page &g, const std::vector<Row> &all) {
    Pen &p = g.p;
    const double left = g.x + g.label;
    const Settings d = default_settings();
    const auto at = [&](auto f) { for (size_t i = 0; i < all.size(); ++i) if (f(all[i])) return static_cast<int>(i); return -1; };
    const auto words_row = [&](const std::wstring &name, const std::vector<std::wstring> &w, int now, bool changed, std::function<void(int)> to, std::function<void(const Box &)> help, const std::wstring &under = {}) {
        const int n = g.row++, count = static_cast<int>(w.size());
        double wide = 0;
        for (const auto &s : w) wide += words(s, {20}).w;
        const double room = g.w - g.label, gap = count > 1 ? std::clamp((room - wide) / (count - 1), 10.0, 25.0) : 0, size = wide + gap * (count - 1) > room ? 20 * room / (wide + gap * (count - 1)) : 20;
        g.row = n;
        const double cy = g.begin(name, 40, changed, false, std::move(help), under);
        double x = left;
        for (int k = 0; k < count; ++k) x += p.word(w[static_cast<size_t>(k)], x, cy, id_of(n, k), n, k, k == now, true, [to, k] { to(k); }, [to, now, count](int s) { to((now + s + count) % count); }, nullptr, size) + gap;
        ++g.row;
    };
    words_row(T(L"Display mode", L"Modo de ecrã"), {T(L"Windowed", L"Em janela"), T(L"Full screen", L"Ecrã inteiro")}, g_set.fullscreen, !g_set.fullscreen, [](int k) { take_mode(k != 0); }, [n = g.row](const Box &b) {
        show_tip(5000 + n, b, nullptr, {T(L"Windowed: the game in a window of the size chosen below.", L"Em janela: o jogo numa janela do tamanho escolhido em baixo."), T(L"Full screen: the game fills the screen, and other programs can come in front at once.", L"Ecrã inteiro: o jogo enche o ecrã, e outros programas podem vir logo para a frente."),
                                                T(L"F11 switches between the window and the full screen while you play.", L"F11 muda entre a janela e o ecrã inteiro durante o jogo.")});
    });
    if (g_set.fullscreen) {   // the screen's own size: only the picture's shape is to be chosen
        for (size_t i = 0; i < all.size(); ++i) if (all[i].value == &g_set.shape) a_row(g, all[i], static_cast<int>(i)), ++g.row;
    } else {   // the window's size, and the picture's shape with it
        const auto own = own_screen();
        const int sw = own.first, sh = own.second;
        const int n = g.row, i = at([](const Row &r) { return r.value == &g_set.shape; });
        const Row *const shape_row = i >= 0 ? &all[static_cast<size_t>(i)] : nullptr;
        const bool plain = !g_set.size_w && g_set.shape == own_shape();
        std::wstring face, more;
        if (g_set.size_w) face = size_text(g_set.size_w, g_set.size_h), more = g_set.shape == 0 ? L"4:3" : g_set.shape == 1 ? L"16:9" : g_set.shape == 2 ? L"16:10" : L"";
        else if (plain) face = T(L"Auto", L"Automática"), more = T(L"as your screen", L"como o teu ecrã");
        else face = g_set.shape == 3 ? T(L"Stretched to the window", L"Esticada à janela") : std::wstring(g_set.shape == 0 ? L"4:3" : g_set.shape == 1 ? L"16:9" : L"16:10"), more = T(L"as your screen", L"como o teu ecrã");
        const Row copy = shape_row ? *shape_row : Row{};
        wchar_t raised[200] = L"";
        if (res_raised()) std::swprintf(raised, 200, T(L"The internal resolution is %dx now, so that the picture is sharp at this size (Look).", L"A resolução interna é agora %dx, para a imagem ficar nítida neste tamanho (Aspeto)."), kScales[g_set.res - 1]);
        const double cy = g.begin(T(L"Resolution", L"Resolução"), raised[0] ? 49 : 40, !plain, false, [n, copy, shape_row](const Box &b) {
            show_tip(5000 + n, b, shape_row ? &copy : nullptr, {T(L"The size of the game's picture, and its shape with it: 16:9 and 16:10 show more of the scenery at the sides, 4:3 is the original one. Auto takes your screen's.", L"O tamanho da imagem do jogo, e com ele o formato: 16:9 e 16:10 mostram mais cenário dos lados, 4:3 é o original. Automática usa o do teu ecrã."),
                                                     T(L"It is the size of the window. The game draws at least that many lines (Look, Internal resolution).", L"É o tamanho da janela. O jogo desenha pelo menos essas linhas (Aspeto, Resolução interna).")});
        }, raised);
        const Box b{left, cy - 20, 330, 40};
        p.field(b, face, more, id_of(n, 0), n, true, [=] {
            std::vector<Item> items{{T(L"Auto", L"Automática"), sw ? size_text(sw, sh) : L"", false, plain, [] { take_size(0, 0, own_shape()); }, {}}};
            for (const Shape &s : shapes()) {
                items.push_back({s.name, L"", true, false, {}, {}});
                for (const auto &[w, h] : s.sizes) items.push_back({size_text(w, h), w == sw && h == sh ? T(L"your screen", L"o teu ecrã") : L"", false, g_set.size_w == w && g_set.size_h == h, [w = w, h = h, k = s.shape] { take_size(w, h, k); }, {}});
            }
            items.push_back({T(L"Without a shape of its own", L"Sem formato próprio"), L"", true, false, {}, {}});
            items.push_back({T(L"Stretched to the window", L"Esticada à janela"), L"", false, g_set.shape == 3, [] { take_size(0, 0, 3); }, {}});
            show_list(id_of(n, 0), b, std::move(items));
        }, {});
        ++g.row;
    }
#ifdef FFX_PAL
    {   // the frame rate: two words with what they mean
        const int n = g.row, i = at([](const Row &r) { return r.rate; });
        const Row copy = i >= 0 ? all[static_cast<size_t>(i)] : Row{};
        const bool pal = !ntsc_disc() && !g_set.hz60;
        const std::wstring name[2] = {T(L"Unlocked", L"Desbloqueadas"), T(L"Original", L"Originais")};
        const std::wstring what[2] = {pal ? T(L"Unlocks framerates over 25 fps.", L"Desbloqueia mais de 25 fps.") : T(L"Unlocks framerates over 30 fps.", L"Desbloqueia mais de 30 fps."), pal ? T(L"Locked 25 fps. Same as the original game.", L"Fixas em 25 fps. Como no jogo original.") : T(L"Locked 30 fps. Same as the original game.", L"Fixas em 30 fps. Como no jogo original.")};
        const double word_w = std::max(126.0, std::max(words(name[0], {20}).w, words(name[1], {20}).w) + 22), text_w = g.w - g.label - word_w;
        double high[2];
        for (int k = 0; k < 2; ++k) high[k] = std::max(27.0, words(what[k], {18, 22}, text_w, true).h + 4);
        const double top = g.y;
        g.begin(T(L"Frame rate", L"Imagens por segundo"), high[0] + high[1] + 10 + 27, g_set.fps60 != d.fps60, false, [n, copy](const Box &b) { show_tip(5000 + n, b, &copy); });
        double y = top + 14;
        for (int k = 0; k < 2; ++k) {
            const bool on = g_set.fps60 == !k, hot = g_hover_id == id_of(n, k);
            const double w = words(name[k], {20}).w;
            p.text(name[k], left, y, {20}, on || hot ? kInk : kQuiet);
            if (on) p.l.fill({left, y + 26, w, 2}, kAmber);
            p.wrapped(what[k], left + word_w, y + 1.5, text_w, {18, 22}, on ? kSoft : kQuiet);
            p.spot({{left, y - 3, g.w - g.label, high[k] + 5}, id_of(n, k), n * 10 + k, 0, true, [k] { change_rate(!k), redraw(); }, {}});
            y += high[k] + 10;
        }
        g.y = std::max(g.y, y + 3), ++g.row;
        // ... and how many at most: with the original's there is nothing to choose, and with one number neither (frame_limits)
        const std::vector<Limit> &limits = frame_limits();
        const int m = g.row, now = frame_limit();
        const std::wstring face = !g_set.fps60 ? (pal ? L"25 fps" : L"30 fps") : limits[static_cast<size_t>(now)].name();
        const double cy = g.begin(T(L"Frame limit", L"Limite de imagens"), 40, false, false, {});
        const Box b{left, cy - 20, 330, 40};
        p.field(b, face, L"", id_of(m, 0), m, g_set.fps60 && limits.size() > 1, [=] {
            std::vector<Item> items;
            for (size_t k = 0; k < limits.size(); ++k) items.push_back({limits[k].name(), L"", false, static_cast<int>(k) == now, [k] { take_limit(static_cast<int>(k)), redraw(); }, {}});
            show_list(id_of(m, 0), b, std::move(items));
        }, {}, limits.size() > 1);
        ++g.row;
    }
#endif
    {
        std::vector<std::wstring> say = {T(L"On: only whole pictures are shown, at your screen's pace. Nothing tears.", L"Ligado: só aparecem imagens inteiras, ao ritmo do teu ecrã. Nada fica cortado."), T(L"Off: the least delay, but fast movement can look cut in two.", L"Desligado: o menor atraso, mas o movimento rápido pode parecer cortado em dois.")};
        if (const Card *c = used_card(); c && (c->name.find(L"AMD") != std::wstring::npos || c->name.find(L"Radeon") != std::wstring::npos))
            say.push_back(T(L"On AMD cards it can cost some pictures a second: until you choose On yourself, the game leaves it to the card.", L"Nas placas AMD pode custar algumas imagens por segundo: enquanto não escolheres Ligado, o jogo deixa isso à placa."));
        // what really happens: on "auto", which the game starts with, the game does without where the card would make it wait for the screen (gpu.cpp choose_present_mode: AMD's in Windows, with Vulkan)
        const Card *const card = used_card();
        const bool amd = card && (card->name.find(L"AMD") != std::wstring::npos || card->name.find(L"Radeon") != std::wstring::npos), without = amd && !g_set.api && in_windows();
        words_row(L"V-Sync", {T(L"On", L"Ligado"), T(L"Off", L"Desligado")}, g_set.vsync == 2 || (!g_set.vsync && without), g_set.vsync && (g_set.vsync == 2) != without, [](int k) { g_set.vsync = k ? 2 : 1, save_settings(), redraw(); }, [n = g.row, say](const Box &b) { show_tip(5000 + n, b, nullptr, say); });
    }
#ifdef FFX_PAL
    if (!ntsc_disc())   // (the Japanese disc runs at the intended speed by itself)
        words_row(T(L"Game speed", L"Velocidade do jogo"), {T(L"Auto", L"Automática"), L"PAL", L"NTSC"}, g_set.speed, g_set.speed != d.speed, [](int k) { set_speed(k), redraw(); }, [n = g.row](const Box &b) {
            show_tip(5000 + n, b, nullptr, {T(L"Final Fantasy X was made in Japan for 60 Hz televisions (NTSC). European televisions ran at 50 Hz (PAL), so the European version plays about 17% slower.", L"O Final Fantasy X foi feito no Japão para televisores de 60 Hz (NTSC). Os europeus funcionavam a 50 Hz (PAL), por isso a versão europeia corre cerca de 17% mais devagar."),
                                                    T(L"Auto uses NTSC, the intended speed. Some spoken lines may drift out of step with the picture. PAL plays as it did in Europe.", L"Automática usa NTSC, a velocidade pretendida. Algumas falas podem ficar desencontradas da imagem. PAL corre como na Europa.")});
        });
#endif
    {
        const int n = g.row;
        const double cy = g.begin(T(L"On-screen info", L"Informação no ecrã"), 40, g_set.fps || g_set.vram, false, [n](const Box &b) {
            show_tip(5000 + n, b, nullptr, {T(L"FPS: a box in the corner with the pictures a second and the time of each one.", L"FPS: uma caixa no canto com as imagens por segundo e o tempo de cada uma."), T(L"VRAM: a line with the video memory in use, the game's and the graphics card's.", L"VRAM: uma linha com a memória de vídeo em uso, a do jogo e a da placa gráfica.")});
        });
        const double w = p.check(L"FPS", left, cy, id_of(n, 0), n, 0, g_set.fps, [] { g_set.fps = !g_set.fps, save_settings(), redraw(); });
        p.check(L"VRAM", left + w + 34, cy, id_of(n, 1), n, 1, g_set.vram, [] { g_set.vram = !g_set.vram, save_settings(), redraw(); });
        ++g.row;
    }
    for (size_t i = 0; i < all.size(); ++i) {   // whatever else is on this tab
        const Row &r = all[i];
        if (r.rate || r.value == &g_set.shape || r.value == &g_set.vsync || r.toggle == &g_set.fullscreen || r.toggle == &g_set.fps || r.toggle == &g_set.vram) continue;
        a_row(g, r, static_cast<int>(i)), ++g.row;
    }
}

// ---- Controls: the keys of the keyboard, in two columns
static void keys_table(Page &g) {
    Pen &p = g.p;
    g.rule(), g.y += 15;
    p.text(T(L"Keyboard", L"Teclado"), g.x, g.y, {24}, kInk);
    const std::wstring note = g_key_msg.empty() ? std::wstring(T(L"Press a line, then the key. A controller works as it is: the names show its buttons. While you play, F1 opens the game's menu; L3 + R3 on a controller.", L"Carrega numa linha e depois na tecla. Um comando funciona tal como está: os nomes mostram os botões dele. Durante o jogo, F1 abre o menu do jogo; L3 + R3 num comando.")) : g_key_msg;
    g.y += 34;
    g.y += p.wrapped(note, g.x, g.y, g.w, {16, 21}, g_key_msg.empty() ? kQuiet : kChosen) + 9;
    static Kept<std::vector<std::vector<std::string>>> kept;
    const std::vector<std::vector<std::string>> keys = kept.get([] { return read_keys(); });
    const double gap = 26, cw = (g.w - gap) / 2, high = 31;
    for (int i = 0; i < kShownActions; ++i) {
        const double x = g.x + (i < 12 ? 0 : cw + gap), cy = g.y + (i % 12 + .5) * high;
        const int id = 3000 + i;
        const bool waits = g_capture == i, hot = waits || g_hover_id == id;
        p.l.fill({x, cy - high / 2, cw, 1}, with(kRule, .7));
        const std::wstring k = waits ? std::wstring(T(L"press a key", L"carrega numa tecla")) : keys_shown(keys[static_cast<size_t>(i)]);
        const double kw = std::min(words(k, {16}).w, cw * .52);
        p.middle(label_of(i), x, cy, {16}, hot ? kInk : kSoft, cw - kw - 14);
        p.middle(k, x + cw - kw, cy, {16}, waits ? kAmber : hot ? kInk : kQuiet, kw + 1);
        p.spot({{x, cy - high / 2 + 1, cw, high - 2}, id, g.row * 10 + i % 12, i / 12, false, [i] { g_capture = i, g_key_msg.clear(), redraw(); }, {}});
    }
    g.y += 12 * high + 14, g.row += 2;
    p.action(g_confirm_keys ? T(L"Press again to restore them", L"Carrega outra vez para as repor") : T(L"Restore the default keys", L"Repor as teclas predefinidas"), g.x, g.y + 14, 3100, g.row * 10, 0, [] {
        if (g_confirm_keys) restore_keys();
        g_confirm_keys = !g_confirm_keys, redraw();
    }, true, 17, g_confirm_keys ? &kBad : nullptr);
    g.y += 38, ++g.row;
}

// ---- Discs: the languages of the texts, each one a disc
#ifdef FFX_PAL
static void discs_page(Page &g, const std::vector<Row> &all) {
    Pen &p = g.p;
    for (size_t i = 0; i < all.size(); ++i) {
        const Row &r = all[i];
        if (!r.texts) continue;
        const int n = g.row;
        for (int k = 0; k < 7; ++k) {
            const int kind = std::min(k, kInternational), id = id_of(n, k);
            const bool on = disc_now() == kind && (kind != kInternational || (g_set.ja_text ? 5 : 6) == k), here = kind == disc_now() || have_kind(kind), hot = g_hover_id == id;
            const double high = 41, cy = g.y + high / 2;
            g.rule();
            const std::wstring name = std::wstring(L"Final Fantasy X") + (kind == kInternational ? L" International" : L"") + L"  \u00b7  " + (kind == kInternational ? k == 5 ? T(L"Japanese", L"Japonês") : T(L"English", L"Inglês") : r.values[static_cast<size_t>(k)]);
            const std::wstring what = std::wstring(here ? L"" : T(L"missing: ", L"falta: ")) + kSerials[kind] + (kind == kInternational ? L", NTSC" : L", PAL");
            const double side = words(what, {17}).w;
            p.middle(name, g.x, cy, {20}, on || hot ? kInk : here ? rgb(205, 189, 167) : kFaint, g.w - side - 20);
            if (on) p.l.fill({g.x, cy + 13.8, std::min(words(name, {20}).w, g.w - side - 20), 2}, kAmber);
            p.middle(what, g.x + g.w - side, cy, {17}, here ? kQuiet : kFaint);
            p.spot({{g.x, cy - high / 2 + 2, g.w, high - 4}, id, n * 10 + k, 0, true, [i, k] { change_value(static_cast<int>(i), k); }, {}});
            g.y += high;
        }
        g.row += 2;
    }
    for (size_t i = 0; i < all.size(); ++i) {
        const Row &r = all[i];
        if (r.texts) continue;
        a_row(g, r, static_cast<int>(i)), ++g.row;
    }
    // what the choice in use needs, and what the first of the Japanese discs is for
    if (const int d = disc_now(); d >= 0) {
        g.rule(), g.y += 14;
        const std::wstring needs = std::wstring(T(L"Your choice needs: ", L"A tua escolha precisa de: ")) + kSerials[d] + (g_set.voices ? std::wstring(L" + ") + kSerials[kFirstJapanese] : std::wstring());
        g.y += p.wrapped(edition(), g.x, g.y, g.w, {17, 23}, kSoft) + 2;
        g.y += p.wrapped(needs, g.x, g.y, g.w, {17, 23}, kSoft) + 4;
        g.y += p.wrapped(std::wstring(T(L"The English voices are on every disc. The Japanese ones come from the first Japanese disc, from 2001: copy them to this PC once, and it can be put away.", L"As vozes inglesas vêm em todos os discos. As japonesas vêm do primeiro disco japonês, de 2001: copia-as uma vez para este PC e depois podes guardar o disco.")), g.x, g.y, g.w, {16, 21}, kQuiet) + 12;
    }
}
#endif

// ---- Advanced: beside its rows the version, the building of the game and all settings at once
static void more_advanced(Page &g) {
    Pen &p = g.p;
    const double left = g.x + g.label, room = g.w - g.label;
    {
        const int n = g.row;
        static Kept<bool> known;
        const bool built = known.get([] { return fully_built(); }), idle = g_disc_missing;
        const std::wstring state = built ? T(L"The game is built for this PC.", L"O jogo já está compilado para este PC.")
                                   : g_skip_compile && program_there() ? T(L"Effects skipped: they are compiled as they first appear (short pauses).", L"Efeitos saltados: são compilados quando aparecem pela 1.ª vez (pausas curtas).")
                                                                       : T(L"The first Play builds the game for this PC from your disc (several minutes, only once).", L"Ao jogar pela primeira vez, o jogo é compilado para este PC a partir do teu disco (vários minutos, só uma vez).");
        const double cy = g.begin(T(L"The game's program", L"O programa do jogo"), 40, false, false, [n](const Box &b) {
            show_tip(5000 + n, b, nullptr, {T(L"The game's code is translated from your disc and compiled for this PC, with its spells and effects.", L"O código do jogo é traduzido do teu disco e compilado para este PC, com as magias e efeitos."), T(L"Only once (and after an update): then nothing makes the game wait while you play. Again only if something is wrong with it.", L"Só uma vez (e depois de uma atualização): depois, o jogo nunca fica à espera enquanto jogas. De novo só se houver algum problema.")});
        }, state);
        p.action(g_confirm_compile ? T(L"Press again to confirm", L"Carrega outra vez para confirmar") : !built && g_skip_compile ? T(L"Compile now", L"Compilar agora") : !built ? T(L"Build it now", L"Compilar já") : T(L"Compile again", L"Compilar de novo"), left, cy, id_of(n, 0), n, 0, [] { compile_again(), redraw(); }, !idle, 20,
                 g_confirm_compile ? &kBad : nullptr);
        ++g.row;
    }
    {
        const int n = g.row;
        std::wstring state = L"v" + version_text();
        if (g_update == kUpChecking) state += L"  \u00b7  " + std::wstring(T(L"Checking\u2026", L"A procurar\u2026"));
        if (g_update == kUpLatest) state += L"  \u00b7  " + std::wstring(T(L"Up to date", L"Est\u00e1s na mais recente"));
        if (g_update == kUpFailed) state += L"  \u00b7  " + std::wstring(T(L"No answer from GitHub", L"Sem resposta do GitHub"));
        const double cy = g.begin(T(L"Version", L"Vers\u00e3o"), 40, false, false, {});
        const double w = p.text(state, left, cy - words(state, {20}).h / 2, {20}, kSoft, room * .62);
        if (g_update == kUpNewer) p.action(T(L"New version: ", L"Vers\u00e3o nova: ") + g_update_tag, left + w + 26, cy, id_of(n, 0), n, 0, [] { open_release(); }, true, 20, &kChosen);
        else p.action(T(L"Check for updates", L"Procurar atualiza\u00e7\u00f5es"), left + w + 26, cy, id_of(n, 0), n, 0, [] { check_updates(), redraw(); }, g_update != kUpChecking, 18);
        ++g.row;
    }
    {
        const int n = g.row;
        const double cy = g.begin(T(L"All settings", L"Todas as definições"), 40, false, false, {});
        p.action(T(L"Default settings", L"Repor predefinições"), left, cy, id_of(n, 0), n, 0, [] { all_defaults(), redraw(); });
        ++g.row;
    }
}

static double body_top() { return 142; }
static double body_end() { return kHigh - 58; }
static void draw_set() {
    Pen p(kSetL);
    const double left = panel_x(), x = left + 48, w = std::min(760.0, g_wide - left - 88);
    p.l.fill({left, 0, g_wide - left, kHigh}, kPanel);
    static const int tops[4] = {0, 2, 3, 4};
    const bool tabs = g_tab != 6 && g_tab != 7;
    if (tabs) {
        double at = x;
        for (int i = 0; i < 4; ++i) {
            const int t = tops[i];
            const std::wstring name = t == 2 ? T(L"Picture", L"Imagem") : tab_name(t);
            const bool on = t == 2 ? in_picture(g_tab) : g_tab == t;
            const auto &n = words(name, {20});
            p.l.put(n, at, 34, on || g_hover_id == 100 + i ? kInk : kQuiet);
            p.spot({{at - 4, 28, n.w + 8, 34}, 100 + i, -2, i, true, [t] { go(t); }, [i](int d) { go(tops[(i + d + 4) % 4]), g_focus_id = 100 + (i + d + 4) % 4; }});
            at += n.w + 32;
        }
        if (g_pad_on) pad_sign(p.l, x - 28, 47, 22, pads::kPrev), pad_sign(p.l, at - 6, 47, 22, pads::kNext);
    }
    {   // the large word, or the three of Picture
        double at = x;
        const std::vector<int> pages = in_picture(g_tab) ? std::vector<int>{2, 1, 5} : std::vector<int>{g_tab};
        for (size_t i = 0; i < pages.size(); ++i) {
            const int t = pages[i], id = 110 + static_cast<int>(i);
            const auto &n = words(page_word(t), {42, 46});
            p.l.put(n, at, 80, t == g_tab ? kInk : g_hover_id == id ? kSoft : rgb(122, 110, 95));
            if (pages.size() > 1) p.spot({{at - 2, 80, n.w + 4, 46}, id, -1, static_cast<int>(i), true, [t] { go(t); }, [i](int d) { static const int s[3] = {2, 1, 5}; const int k = (static_cast<int>(i) + d + 3) % 3; go(s[k]), g_focus_id = 110 + k; }});
            at += n.w + 30;
        }
    }
    const std::vector<Row> all = rows();
    const double top = body_top(), end = body_end();
    p.l.clip({left, top - 1, g_wide - left, end - top + 1});
    Page g{p, x, top - g_scroll, w};
    for (const Row &r : all) if (r.label && !r.rate) g.label = std::max(g.label, std::min(270.0, words(r.label, {20}).w + 20 + 33));   // (as wide as the names ask, up to a third; longer ones go on in a second line)
    const auto names = [&](std::initializer_list<const wchar_t *> of) { for (const wchar_t *n : of) g.label = std::max(g.label, std::min(270.0, words(n, {20}).w + 20 + 33)); };
    if (g_tab == 4) names({T(L"The game's program", L"O programa do jogo"), T(L"All settings", L"Todas as definições")});
    if (g_tab == 2) {
        g.label = kLabel;
        names({T(L"On-screen info", L"Informação no ecrã"), T(L"Game speed", L"Velocidade do jogo"), T(L"Frame rate", L"Imagens por segundo"), T(L"Frame limit", L"Limite de imagens"), T(L"Resolution", L"Resolução"), T(L"Display mode", L"Modo de ecrã"), T(L"Picture shape", L"Formato da imagem")});
        display_page(g, all);
    }
#ifdef FFX_PAL
    else if (g_tab == 6) discs_page(g, all);
#endif
    else for (size_t i = 0; i < all.size(); ++i) {
        a_row(g, all[i], static_cast<int>(i)), ++g.row;
        if (all[i].toggle == &g_set.mods && all.size() > 2) g.y += 4;
    }
    if (g_tab == 3) keys_table(g);
    if (g_tab == 4) more_advanced(g);
    if (g_tab == 1 && !all.empty()) {   // the resolution for this card
        info_for(&all[0]);
        if (!g_side.advice.empty()) g.rule(), g.y += 12, g.y += p.wrapped(g_side.advice, g.x, g.y, g.w, {17, 23}, kSoft) + 10;
    }
    g.rule();
    p.l.unclip();
    const double high = g.y + 1 + g_scroll - top;
    g_scroll_most = std::max(0.0, high - (end - top));
    if (g_scroll > g_scroll_most) g_scroll = g_scroll_most, g_redo = true;   // (the page became shorter)
    if (g_scroll_most > 0) {
        const double track = end - top, part = track / high * track;
        p.l.fill({x + w + 20, top, 2, track}, with(kRule, .8)), p.l.fill({x + w + 19, top + (track - part) * g_scroll / g_scroll_most, 4, part}, kLine);
    }
    for (Spot &s : p.spots) if (s.b.y > 120 && (s.b.bottom() < top + 4 || s.b.y > end - 4)) s.b.w = 0;   // (scrolled away: the mouse does not find it, the keys do)
    // at the bottom: the video memory of what is on, and this page back to its defaults
    const double fy = kHigh - 30;
    double used = 0;
    if (g_tab == 1 || g_tab == 5) {
        info_for(nullptr);
        const bool full = g_side.vram_total > 0 && g_side.vram_need > g_side.vram_total * .9;
        std::wstring t = std::wstring(T(L"Video memory: about ", L"Memória de vídeo: cerca de ")) + gb(g_side.vram_need) + (g_side.vram_total > 0 ? std::wstring(T(L" of ", L" de ")) + gb(g_side.vram_total) : std::wstring());
        if (full) t = std::wstring(T(L"Too little memory: lower the resolution", L"Pouca memória: baixa a resolução")) + L"  \u00b7  " + gb(g_side.vram_need) + T(L" of ", L" de ") + gb(g_side.vram_total);
        used = p.text(t, x, fy - 10, {16}, full ? kBad : kQuiet, w * .66);
    }
    if (const int n = changed_in_tab(); n && g_tab != 7) {
        const std::wstring t = std::wstring(T(L"Reset this page (", L"Repor esta página (")) + std::to_wstring(n) + L")";
        const double tw = std::min(words(t, {16}).w, w - used - 20);
        p.action(t, x + w - tw, fy, 120, 900, 0, [] { for (const Row &r : rows()) reset_row(r); if (g_tab == 2) take_size(0, 0, own_shape()), reset_display(); save_settings(), redraw(); }, true, 16);
    }
}

static void draw_back() {
    Pen p(kBackL);
    const std::wstring t = T(L"Back", L"Voltar");
    const double at = g_pad_on ? 62 : 32;
    if (g_pad_on) pad_sign(p.l, 43, kHigh - 45, 23, pads::kBack);
    p.text(t, at, kHigh - 58, {20}, kInk);
    p.spot({{26, kHigh - 66, at - 26 + words(t, {20}).w + 6, 40}, 130, 999, 0, false, [] { close_settings(); }, {}});
    p.l.shadow(8, 1, rgb(0, 0, 0, .9));
}

// ---- the first page
static std::wstring state_line() {
    if (g_disc_missing) return {};
    static Kept<bool> built;
    const bool compiled = built.get([] { return fully_built(); });
    if (const int with = compiled ? mods_on() : 0) return T(L"Playing with mods: ", L"A jogar com mods: ") + std::to_wstring(with);
    if (compiled) return {};
    return g_skip_compile && program_there() ? T(L"Effects skipped: they are compiled as they first appear (short pauses).", L"Efeitos saltados: são compilados quando aparecem pela 1.ª vez (pausas curtas).")
                                             : T(L"The first Play builds the game for this PC from your disc (several minutes, only once).", L"Ao jogar pela primeira vez, o jogo é compilado para este PC a partir do teu disco (vários minutos, só uma vez).");
}
static void language_list(int id, const Box &b) {
    std::vector<Item> items;
    for (int l = 0; l < kLangCount; ++l) items.push_back({lang_name(l), L"", false, l == g_lang, [l] { set_lang(l), save_language(), redraw(); }, {}});
    show_list(id, b, std::move(items));
}
static void draw_title() {   // FFX, and under it RECOMP as wide
    Pen p(kTitleL);
    const double x = 60, big = 150.0 / (119 + 100 * .235), top = kHigh - 50 - 150 + 2 * big;
    p.l.letters(paint::lettering("ffx"), x + big, top, big, kLetters);
    p.l.letters(paint::lettering("recomp"), x + big, top + 115 * big, big * .235, kLetters);
    p.l.shadow(10, 1, rgb(24, 14, 8, .55));
}
static void draw_home() {
    Pen p(kHomeL);
    struct Link { std::wstring name; int id; std::function<void()> act; };
    std::vector<Link> links;
    if (g_update == kUpNewer) links.push_back({T(L"New version: ", L"Vers\u00e3o nova: ") + g_update_tag, 10, [] { open_release(); }});
#ifdef FFX_PAL
    links.push_back({tab_name(6), 11, [] { open_settings(6); }});
#endif
    links.push_back({tab_name(7), 12, [] { open_settings(7); }}), links.push_back({T(L"Settings", L"Definições"), 13, [] { open_settings(2); }});
    links.push_back({lang_name(g_lang), 14, {}});
    double at = g_wide - 60 - 20;
    for (size_t i = links.size(); i-- > 0;) {
        const Link &l = links[i];
        const bool lang = l.id == 14;
        const auto &n = words(l.name, {20});
        at -= n.w;
        const bool hot = g_hover_id == l.id || (lang && g_list.open && g_list.from_id == 14);
        p.l.put(n, at, 36, l.id == 10 ? kChosen : hot ? kInk : rgb(244, 234, 219, .93));
        if (lang) p.arrow(at + n.w + 8, 49, hot ? kInk : kSoft);
        const Box b{at - 8, 28, n.w + (lang ? 30 : 16), 42};
        p.spot({b, l.id, 0, static_cast<int>(i), false, lang ? std::function<void()>([b] { language_list(14, {g_wide - 60 - 210, b.y + 2, 210, 40}); }) : l.act, {}});
        at -= 36;
    }
    if (const std::wstring s = state_line(); !s.empty()) {
        const auto &n = words(s, {16}, g_wide - 480);
        p.l.put(n, g_wide - 60 - std::min(n.w, g_wide - 480), kHigh - 40, rgb(244, 234, 219, .78));
    }
    p.l.shadow(9, 1, rgb(24, 14, 8, .62));
}
// (a second, quieter thing to start has its place left of it, on the dark ground: a word as the links are, ending at play_box().x - 36, on the line of Play)
static Box play_box() { return {g_wide - 60 - 250, kHigh - 44 - 92, 250, 92}; }
static Box play_line() { const Box b = play_box(); return {b.x, b.bottom() - 17.5, b.w, 1.5}; }
static double play_size() { return 44.0 / 106; }
static const paint::Outline &play_word() { return paint::lettering(lang_code(g_lang)); }
static void draw_play() {
    Pen p(kPlayL);
    const Box b = play_box();
    const paint::Outline &o = play_word();
    const double s = play_size();
    p.l.letters(o, b.x + (b.w - o.width * s) / 2, b.y + 14 + 3 * s, s, kLetters);
    if (g_pad_on && g_play_at < 0) pad_sign(p.l, b.x + (b.w - o.width * s) / 2 - 34, b.y + 14 + 53 * s, 22, pads::kStart);
    p.spot({b, 1, 1, 0, false, [] { press_play(); }, {}});
    p.l.shadow(8, 1, rgb(24, 14, 8, .75));
}
static void draw_volume() {
    Pen p(kVolL);
    static const auto cone = paint::outline("M4 9.5 4 14.5 7.5 14.5 12 18.5 12 5.5 7.5 9.5Z"), wave = paint::outline("M15.5 9C17.2 10.4 17.2 13.6 15.5 15", false), more = paint::outline("M18.3 6.5C21.6 9.4 21.6 14.6 18.3 17.5", false), cross = paint::outline("M16 9.5 21 14.5M21 9.5 16 14.5", false);
    const double x = 35, y = 33, s = 22.0 / 24;
    p.l.shape(cone, x, y, s, kInk), p.l.shape(cone, x, y, s, kInk, 1.8);
    const double v = loudness();
    if (v <= 0) p.l.shape(cross, x, y, s, kInk, 1.8);
    else { p.l.shape(wave, x, y, s, kInk, 1.8); if (v >= .45) p.l.shape(more, x, y, s, kInk, 1.8); }
    p.spots.push_back({{24, 22, 44, 44}, 2, -5, 0, false, [] { if (g_volume <= .004) g_volume = .4; g_sound = !g_sound, keep_sound(), redraw(kVolL); }, [](int d) { set_volume((loudness() > 0 ? g_volume : 0) + d * .05, true); }});
    p.l.shadow(5, 1, rgb(0, 0, 0, .8));
}
static bool volume_open() { return g_hover_id == 2 || g_hover_id == 3 || g_volume_drag || (g_keys_used && g_focus_id == 2); }

// ---- what is asked, what is going on, what went wrong
struct Answer { std::wstring label, note; Colour note_colour; int number; };
struct Question { std::wstring title, text; std::vector<Answer> answers; int back = 2; };   // back: the answer that changes nothing and starts nothing: Escape's
static Question question();
static void draw_ask() {
    Pen p(kAskL);
    const Shown s = shown();
    if (s == kAsk || s == kNotice) {   // on the settings' panel
        const double left = panel_x(), x = left + 48, w = std::min(700.0, g_wide - left - 88);
        p.l.fill({left, 0, g_wide - left, kHigh}, rgb(21, 16, 12, .965));
        Question q;
        if (s == kNotice) {
            q.title = g_notice.title, q.text = g_notice.text;
            for (size_t i = 0; i < g_notice.answers.size(); ++i) q.answers.push_back({g_notice.answers[i].first, L"", kQuiet, static_cast<int>(i)});
        } else q = question();
        const double title_h = words(q.title, {36, 42}, w, true).h, text_h = words(q.text, {19, 27}, w, true).h;
        double all = title_h + 16 + text_h + 22;
        std::vector<double> high;
        for (const Answer &a : q.answers) high.push_back(a.note.empty() ? 54 : 44 + words(a.note, {17, 22}, w, true).h + 10), all += high.back();
        double y = std::max(34.0, (kHigh - all) * .42);
        y += p.wrapped(q.title, x, y, w, {36, 42}, s == kNotice && g_notice.bad ? kInk : kInk) + 16;
        y += p.wrapped(q.text, x, y, w, {19, 27}, kSoft) + 22;
        for (size_t i = 0; i < q.answers.size(); ++i) {
            const Answer &a = q.answers[i];
            const int id = 200 + a.number;
            const bool hot = g_hover_id == id, first = i == 0;
            p.l.fill({x, y, w, 1}, kRule);
            const double cy = a.note.empty() ? y + 27 : y + 25;
            p.middle(a.label, x, cy, {22}, hot || first ? kInk : kSoft);
            if (g_pad_on && (hot || (first && g_hover_id < 200))) pad_sign(p.l, x - 26, cy, 22, pads::kConfirm);
            if (hot || (first && g_hover_id < 200)) p.l.fill({x, cy + 15.5, words(a.label, {22}).w, 2}, kAmber);
            if (!a.note.empty()) p.wrapped(a.note, x, y + 45, w, {17, 22}, a.note_colour);
            p.spot({{x, y + 3, w, high[i] - 6}, id, static_cast<int>(i), 0, false, [s, a] {
                        if (s == kNotice) { const auto act = g_notice.answers[static_cast<size_t>(a.number)].second; g_notice.open = false, redraw(), act(); }
                        else card_answer(a.number);
                        redraw();
                    }, {}});
            y += high[i];
        }
        p.l.fill({x, y, w, 1}, kRule);
        return;
    }
    // over the picture, at the right of the title
    const double x = std::max(330.0, g_wide * .40), w = g_wide - 60 - x;
    if (s == kNoDisc) {
        const std::wstring title = T(L"Which disc do you play?", L"Com que disco jogas?");
        std::wstring text = std::wstring(T(L"FFX Recomp plays your own Final Fantasy X. It needs the image (.iso) of a European disc, or of the Japanese International one.", L"O FFX Recomp corre o teu próprio Final Fantasy X. Precisa da imagem (.iso) de um disco europeu, ou do japonês International."));
        if (!g_other_discs.empty()) text += std::wstring(L"\n") + T(L"Images found that are not that version:", L"Imagens encontradas que não são essa versão:") + g_other_discs;
        const double th = words(text, {19, 27}, w, true).h, all = 44 + 14 + th + 24 + 34;
        double y = kHigh - 60 - all;
        g_ground_x = x / g_wide, g_ground_y = y / kHigh;
        p.text(title, x, y, {36, 44}, kInk), y += 58;
        y += p.wrapped(text, x, y, w, {19, 27}, rgb(244, 234, 219, .9)) + 24;
        const double aw = p.action(T(L"Choose a file\u2026", L"Escolher ficheiro\u2026"), x, y + 15, 210, 1, 0, [] { if (choose_iso(g_win)) disc_chosen(); redraw(); }, true, 24);
        p.action(T(L"Open the game folder", L"Abrir a pasta do jogo"), x + aw + 40, y + 16, 211, 1, 1, [] { make_dirs(g_dir + L"\\games\\ffx"); ShellExecuteW(g_win, L"open", (g_dir + L"\\games\\ffx").c_str(), nullptr, nullptr, SW_SHOWNORMAL); }, true, 19);
        p.l.shadow(9, 1, rgb(18, 11, 7, .7));
        return;
    }
    // being prepared
    const bool films = g_scenery_run == 2, making = g_scenery_run != 0;
    const std::wstring title = making ? films ? T(L"Making all the HD films", L"A fazer todos os filmes em HD") : T(L"Making all the HD scenery", L"A fazer todos os cenários em HD") : T(L"Preparing the game for this PC", L"A preparar o jogo para este PC");
    const std::wstring what = making ? films ? T(L"The films are read from your disc, cleaned and made larger on this PC.", L"Os filmes s\u00e3o lidos do teu disco, limpos e aumentados neste PC.") : T(L"The painted backgrounds are read from your disc and made sharper on this PC.", L"Os fundos pintados são lidos do teu disco e feitos mais nítidos neste PC.")
                                     : T(L"The game's code is translated from your disc and compiled for this PC, with its spells and effects.", L"O código do jogo é traduzido do teu disco e compilado para este PC, com as magias e efeitos.");
    const bool skip = program_built() && !making;
    const std::wstring note = making ? T(L"You can stop at any time: what is made stays, and the next time goes on from there.", L"Podes parar quando quiseres: o que estiver feito fica, e da próxima vez continua daí.")
                              : skip ? T(L"Skipping: effects are compiled while you play, with short pauses the first time.", L"Ao saltar, os efeitos são compilados durante o jogo, com pausas curtas na primeira vez.")
                                     : T(L"Only once (and after an update): then nothing makes the game wait while you play.", L"Só uma vez (e depois de uma atualização): depois, o jogo nunca fica à espera enquanto jogas.");
    const std::wstring now = g_prog_text.empty() ? std::wstring(T(L"Starting...", L"A começar...")) : g_prog_text;
    const double what_h = words(what, {19, 26}, w, true).h, note_h = words(note, {16, 21}, w, true).h, now_h = words(now, {18, 24}, w - 70, true).h;
    double y = kHigh - 56 - (46 + 10 + what_h + 26 + 24 + now_h + 8 + note_h + 26 + 30);
    g_ground_x = x / g_wide, g_ground_y = y / kHigh;
    p.text(title, x, y, {36, 44}, kInk), y += 56;
    y += p.wrapped(what, x, y, w, {19, 26}, rgb(244, 234, 219, .9)) + 26;
    g_busy_line = {x, y - 12, w, 24}, y += 24;   // (the line of light, drawn by the card: it moves)
    p.wrapped(now, x, y, w - 70, {18, 24}, kInk);
    const std::wstring part = std::to_wstring(g_total ? g_done * 100 / g_total : 0) + L" %";
    p.text(part, x + w - words(part, {18, 24}).w, y, {18, 24}, kInk), y += now_h + 8;
    y += p.wrapped(note, x, y, w, {16, 21}, rgb(244, 234, 219, .74)) + 26;
    double at = x;
    if (skip) at += p.action(T(L"Skip and play", L"Saltar e jogar"), at, y + 14, 220, 1, 0, [] { skip_and_play(); }, true, 21) + 36;
    if (g_pad_on) pad_sign(p.l, at + 11, y + 14, 22, pads::kBack), at += 32;
    p.action(T(L"Cancel", L"Cancelar"), at, y + 14, 221, 1, 1, [] { cancel_busy(); }, true, 21);
    p.l.shadow(9, 1, rgb(18, 11, 7, .72));
}

// ---- over the page: an open list, or what a question mark says
static void draw_pop() {
    Pen p(kPopL);
    if (g_list.open) {
        List &L = g_list;
        const double item = 35.5, head = 34;
        double wide = L.at.w, high = 12;
        for (const Item &e : L.items) wide = std::max(wide, std::min(560.0, words(e.text, {19}).w + (e.more.empty() ? 0 : words(e.more, {17}).w + 24) + 44)), high += e.head ? head : item;
        const double below = kHigh - 14 - (L.at.bottom() + 1), above = L.at.y - 14, most = std::min(L.stays ? 420.0 : 340.0, std::max(below, above));
        L.up = std::min(high, most) > below && above > below;
        const double h = std::min(high, std::min(most, L.up ? above : below)), x = std::min(L.at.x, g_wide - 16 - wide);
        const Box b{x, L.up ? L.at.y - 1 - h : L.at.bottom() + 1, wide, h};
        L.most = std::max(0.0, high - h);
        const auto place = [&](int n) { double y = 6; for (int i = 0; i < n; ++i) y += L.items[static_cast<size_t>(i)].head ? head : item; return y; };
        if (L.scroll < 0) L.scroll = L.pick >= 0 ? place(L.pick) - h / 2 + item / 2 : 0;
        L.scroll = std::clamp(L.scroll, 0.0, L.most);
        for (int i = 0; i < 9; ++i) p.l.round({b.x - i * 2.0, b.y + 6 - i * 1.6, b.w + i * 4.0, b.h + i * 3.4}, 3 + i * 2, rgb(0, 0, 0, .055));
        p.l.fill(b, kTip), p.l.clip(b);
        double y = b.y + 6 - L.scroll;
        for (size_t i = 0; i < L.items.size(); ++i) {
            const Item &e = L.items[i];
            const int id = 300 + static_cast<int>(i);
            const double eh = e.head ? head : item;
            if (e.head) p.middle(e.text, b.x + 16, y + eh / 2 + 4, {16}, kQuiet);
            else {
                const bool hot = L.pick == static_cast<int>(i);
                if (hot) p.l.fill({b.x, y, b.w, eh}, kLit);
                const double side = e.more.empty() ? 0 : words(e.more, {17}).w;
                p.middle(e.text, b.x + 16, y + eh / 2, {19}, e.chosen ? kChosen : kInk, b.w - 32 - side - (side > 0 ? 14 : 0));
                if (side > 0) p.middle(e.more, b.right() - 16 - side, y + eh / 2 + 1, {17}, kQuiet);
                if (g_list_icons && i) pad_glyphs(p.l, b.right() - 14, y + eh / 2, 20, static_cast<int>(i) - 1);
                if (y + eh > b.y + 2 && y < b.bottom() - 2) p.spots.push_back({{b.x, std::max(y, b.y), b.w, std::min(y + eh, b.bottom()) - std::max(y, b.y)}, id, static_cast<int>(i), 0, false, [i] { take_item(static_cast<int>(i)); }, {}});
            }
            y += eh;
        }
        p.l.unclip();
        if (L.most > 0) { const double part = h / high * h; p.l.fill({b.right() - 6, b.y + (h - part) * L.scroll / L.most, 4, part}, kLine); }
        return;
    }
    if (!g_tip.open) return;
    const Tip &t = g_tip;
    const Style say{18, 25.5};
    const double wide = 500, inner = wide - 36, x = std::min(t.row.x + 150, g_wide - 24 - wide);
    std::vector<std::wstring> paragraphs = t.own;
    if (paragraphs.empty()) {
        for (size_t from = 0; from < t.side.text.size();) {
            const size_t to = std::min(t.side.text.find(L"\n\n", from), t.side.text.size());
            paragraphs.push_back(t.side.text.substr(from, to - from)), from = to + 2;
        }
    }
    double high = 30;
    for (size_t i = 0; i < paragraphs.size(); ++i) high += words(paragraphs[i], say, inner, true).h + (i ? 8 : 0);
    if (!t.side.facts.empty()) high += 8 + static_cast<double>(t.side.facts.size()) * 23;
    const double picture = compare::height(t.compare, inner, kHigh - 40 - high);
    if (picture > 0) high += picture + 12;
    double y = t.row.y + 8 - high;   // above its row, or below it, or wherever it has room
    if (y < 12) y = t.row.bottom() - 8 + high < kHigh - 12 ? t.row.bottom() - 8 : std::max(12.0, (kHigh - high) / 2);
    const Box b{x, y, wide, high};
    g_tip_box = b;
    for (int i = 0; i < 9; ++i) p.l.round({b.x - i * 2.0, b.y + 6 - i * 1.6, b.w + i * 4.0, b.h + i * 3.4}, 3 + i * 2, rgb(0, 0, 0, .055));
    p.l.fill(b, kTip), p.l.clip(b);
    y += 15;
    for (size_t i = 0; i < paragraphs.size(); ++i) y += (i ? 8 : 0), y += p.wrapped(paragraphs[i], x + 18, y, inner, say, rgb(239, 226, 207));
    if (!t.side.facts.empty()) y += 8;
    for (const auto &f : t.side.facts) p.text(f.first, x + 18, y, {16, 23}, kQuiet, inner * .5), p.text(f.second, x + 18 + inner - std::min(words(f.second, {16, 23}).w, inner * .62), y, {16, 23}, kSoft, inner * .62), y += 23;
    if (picture > 0) compare::draw(p.l, t.compare, {x + 18, y + 10, inner, picture});
    p.l.unclip();
    p.spots.push_back({b, 298, 0, 0, false, [] {}, {}});   // (pressed itself, it stays)
}
static void draw_fps() {
    Pen p(kFpsL);
    p.text(std::to_wstring(g_shown_fps) + L" FPS", 78, 33, {15, 0, true, true}, rgb(255, 233, 176));
    p.l.shadow(2.5, 1, rgb(0, 0, 0, 1));
}

static void draw_layer(LayerNo n) {
    const Box whole{0, 0, g_wide, kHigh};
    Box b = whole;
    switch (n) {
    case kSetL: b = {panel_x(), 0, g_wide - panel_x(), kHigh}; break;
    case kTitleL: b = {30, kHigh - 230, 280, 230}; break;
    case kBackL: b = {0, kHigh - 90, 260, 90}; break;
    case kVolL: b = {12, 12, 70, 64}; break;
    case kPlayL: b = {play_box().x - 20, play_box().y - 10, play_box().w + 40, 74}; break;
    case kFpsL: b = {60, 20, 130, 46}; break;
    default: break;
    }
    const auto dot = [](double v) { return std::floor(v * g_unit); };   // (whole dots: nothing is made soft)
    const Drawing keeps;   // (what the page reads of the disk is read once in a second: the mouse has it drawn many times in one)
    paint::tidy();
    const double x0 = dot(b.x) / g_unit, y0 = dot(b.y) / g_unit;
    const int w = static_cast<int>(std::ceil((b.x + b.w - x0) * g_unit)), h = static_cast<int>(std::ceil((b.y + b.h - y0) * g_unit));
    g_box[n] = {x0, y0, w / g_unit, h / g_unit};
    if (!g_layer[n].begin(w, h, g_unit, x0, y0)) return;
    static void (*const how[kLayers])() = {draw_title, draw_home, draw_set, draw_back, draw_volume, draw_play, draw_ask, draw_pop, draw_fps};
    g_redo = false, how[n](), g_layer[n].end();
    if (g_redo && g_layer[n].begin(w, h, g_unit, x0, y0)) how[n](), g_layer[n].end();
}
}  // namespace view
