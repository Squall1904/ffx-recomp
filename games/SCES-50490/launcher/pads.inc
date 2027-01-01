// pads.inc: the launcher with a controller. The pads are read by the SDL2.dll that comes with the game (bin\SDL2.dll), as the game does it: Xbox, PlayStation, Nintendo and every other pad it knows, Steam's own
// ones too. Without that file XInput, which Windows has. A thread of its own looks at them and tells the window what was pressed (WM_APP + 21); what that means is said in view_run.inc (pad). Nothing is told
// while another window is in front, and the pads are let go of before the game starts.
#include <xinput.h>

namespace pads {
enum Said { kUp, kDown, kLeft, kRight, kConfirm, kBack, kPrev, kNext, kHelp, kStart, kSaid };
enum Kind { kPlayStation, kXbox, kNintendo };   // what is written on its buttons
static std::atomic<bool> g_end{false}, g_nintendo_right{true};   // g_nintendo_right: the setting "Nintendo layout": A, at the right, confirms
static std::atomic<int> g_there{0}, g_held{0};                   // how many pads; how many of their buttons are down (the game must not get the one that started it)
static std::atomic<unsigned long long> g_used_at{0};             // when one of them was last down, or a stick held (GetTickCount64)
static std::atomic<int> g_icons{-1};                             // the setting "Button icons": -1 as the pad has them, else a Kind
static std::atomic<unsigned> g_pretend{0};                       // (tests) FFX_PAD_TEST=<vendor>:<product>: a pad that is not there, and which of its buttons are down
static std::thread g_thread;
static HWND g_tell = nullptr;

// Buttons as SDL numbers them. It names a Nintendo pad's by their letters and every other pad's by their places
enum { kA, kB, kX, kY, kSelect, kGuide, kMenu, kLeftStick, kRightStick, kL1, kR1, kPadUp, kPadDown, kPadLeft, kPadRight, kButtons };
struct State { unsigned down = 0; double x = 0, y = 0; };
struct Pad { void *pad = nullptr; int id = -1; Kind kind = kXbox; bool letters = false; int way = -1; };   // letters: a Nintendo one. way: where its stick is held

// What the buttons say, as in the game (host/window.cpp face_button): with the Nintendo layout A, at the right, confirms; without it the button at the bottom, as on every other pad
static unsigned said_by(Pad &p, const State &s) {
    const int icons = g_icons;
    const bool nintendo = icons < 0 ? p.kind == kNintendo : icons == kNintendo, over = p.letters ? !g_nintendo_right : nintendo && g_nintendo_right;
    const auto is = [&](int b) { return (s.down >> b) & 1; };
    unsigned r = is(over ? kB : kA) << kConfirm | is(over ? kA : kB) << kBack | is(kL1) << kPrev | is(kR1) << kNext | (is(kX) | is(kY)) << kHelp | is(kMenu) << kStart;
    r |= is(kPadUp) << kUp | is(kPadDown) << kDown | is(kPadLeft) << kLeft | is(kPadRight) << kRight;
    // the stick: one of four ways, and it keeps it until it is let go of well below where it was taken
    const double ax = std::fabs(s.x), ay = std::fabs(s.y), most = std::max(ax, ay);
    if (most < .38) p.way = -1;
    else if (most > .58 && (p.way < 0 || std::fabs(ax - ay) > .2)) p.way = ax > ay ? s.x < 0 ? kLeft : kRight : s.y < 0 ? kUp : kDown;
    if (p.way >= 0) r |= 1u << p.way;
    return r;
}

struct Sdl {
    HMODULE dll = nullptr;
    void (*SetMainReady)(); int (*SetHint)(const char *, const char *); int (*Init)(unsigned); void (*Quit)(); int (*NumJoysticks)(); int (*IsGameController)(int); int (*JoystickGetDeviceInstanceID)(int);
    void *(*GameControllerOpen)(int); void (*GameControllerClose)(void *); int (*GameControllerGetAttached)(void *); int (*GameControllerGetType)(void *); const char *(*GameControllerName)(void *);
    unsigned char (*GameControllerGetButton)(void *, int); short (*GameControllerGetAxis)(void *, int); void (*GameControllerUpdate)(); void *(*RWFromFile)(const char *, const char *); int (*GameControllerAddMappingsFromRW)(void *, int);
    template <class F> bool get(F &f, const char *name) { f = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(dll, name))); return f != nullptr; }
    bool open() {
        dll = LoadLibraryW((g_dir + L"\\bin\\SDL2.dll").c_str());
        if (!dll) dll = LoadLibraryW((build_dir() + L"\\SDL2.dll").c_str());
        if (!dll) return false;
#define FFX_GET(n) get(n, "SDL_" #n)
        if (!(FFX_GET(SetMainReady) && FFX_GET(SetHint) && FFX_GET(Init) && FFX_GET(Quit) && FFX_GET(NumJoysticks) && FFX_GET(IsGameController) && FFX_GET(JoystickGetDeviceInstanceID) && FFX_GET(GameControllerOpen) &&
              FFX_GET(GameControllerClose) && FFX_GET(GameControllerGetAttached) && FFX_GET(GameControllerGetType) && FFX_GET(GameControllerName) && FFX_GET(GameControllerGetButton) && FFX_GET(GameControllerGetAxis) &&
              FFX_GET(GameControllerUpdate) && FFX_GET(RWFromFile) && FFX_GET(GameControllerAddMappingsFromRW))) return false;
#undef FFX_GET
        SetMainReady();
        SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");   // (SDL has no window here: whether ours is in front is asked before anything is told)
        SetHint("SDL_JOYSTICK_RAWINPUT", "0"), SetHint("SDL_JOYSTICK_THREAD", "1");
        if (Init(0x2000) != 0) return false;   // (the game controllers)
        if (void *const f = RWFromFile(to_utf8(build_dir() + L"\\gamecontrollerdb.txt").c_str(), "rb")) GameControllerAddMappingsFromRW(f, 1);   // (the player's own, as for the game)
        pretend();
        return true;
    }
    // (tests) a pad that is not there: SDL's own virtual one, with the numbers of a real kind
    struct Virtual { unsigned short version, type, axes, buttons, hats, vendor, product, padding; unsigned button_mask, axis_mask; const char *name; void *user; void *f[8]; };
    void *virtual_pad = nullptr;
    int (*JoystickSetVirtualButton)(void *, int, unsigned char) = nullptr;
    void pretend() {
        char v[32];
        unsigned vendor = 0, product = 0;
        if (!GetEnvironmentVariableA("FFX_PAD_TEST", v, sizeof v) || std::sscanf(v, "%x:%x", &vendor, &product) != 2) return;
        int (*attach)(const Virtual *) = nullptr;
        void *(*open)(int) = nullptr;
        if (!get(attach, "SDL_JoystickAttachVirtualEx") || !get(open, "SDL_JoystickOpen") || !get(JoystickSetVirtualButton, "SDL_JoystickSetVirtualButton")) return;
        Virtual d{};
        d.version = 1, d.type = 1, d.axes = 6, d.buttons = 15, d.vendor = static_cast<unsigned short>(vendor), d.product = static_cast<unsigned short>(product), d.name = "a pad for tests";
        if (const int i = attach(&d); i >= 0) virtual_pad = open(i);
    }
    State look(void *pad) {
        State s;
        for (int b = 0; b < kButtons; ++b) s.down |= static_cast<unsigned>(GameControllerGetButton(pad, b) != 0) << b;
        s.x = GameControllerGetAxis(pad, 0) / 32768.0, s.y = GameControllerGetAxis(pad, 1) / 32768.0;
        return s;
    }
};
struct Plain {   // XInput
    DWORD(WINAPI *get)(DWORD, XINPUT_STATE *) = nullptr;
    ULONGLONG next[4] = {};
    bool open() {
        for (const wchar_t *n : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"})
            if (const HMODULE dll = LoadLibraryW(n)) if ((get = reinterpret_cast<decltype(get)>(reinterpret_cast<void *>(GetProcAddress(dll, "XInputGetState")))) != nullptr) return true;
        return false;
    }
    bool look(int i, State &s) {   // (asking for one that is not there takes long: now and then only)
        XINPUT_STATE x{};
        if (GetTickCount64() < next[i]) return false;
        if (get(static_cast<DWORD>(i), &x) != ERROR_SUCCESS) return next[i] = GetTickCount64() + 1500 + static_cast<ULONGLONG>(i) * 90, false;
        static const std::pair<int, int> of[] = {{0x1000, kA}, {0x2000, kB}, {0x4000, kX}, {0x8000, kY}, {0x10, kMenu}, {0x20, kSelect}, {0x100, kL1}, {0x200, kR1}, {1, kPadUp}, {2, kPadDown}, {4, kPadLeft}, {8, kPadRight}};
        for (const auto &[bit, b] : of) if (x.Gamepad.wButtons & bit) s.down |= 1u << b;
        s.x = x.Gamepad.sThumbLX / 32768.0, s.y = -x.Gamepad.sThumbLY / 32768.0;
        return true;
    }
};

static bool in_front() {
    static const bool tested = GetEnvironmentVariableW(L"FFX_LAUNCHER_SILENT", nullptr, 0) > 0;   // (a desktop that nobody sees has no window in front)
    return tested || GetForegroundWindow() == g_tell;
}
static void run() {
    Sdl sdl;
    Plain plain;
    const bool by_sdl = sdl.open(), any = by_sdl || plain.open();
    std::vector<Pad> all;
    if (!by_sdl) all.resize(4);
    unsigned was = 0;
    int held_way = -1;
    ULONGLONG again = 0, looked = 0;
    while (!g_end && any) {
        const ULONGLONG now = GetTickCount64();
        unsigned said = 0, buttons = 0;
        int kind = -1, there = 0;
        if (by_sdl) {
            if (sdl.virtual_pad) for (int b = 0; b < kButtons; ++b) sdl.JoystickSetVirtualButton(sdl.virtual_pad, b, (g_pretend >> b) & 1);
            sdl.GameControllerUpdate();
            if (now - looked > 300 || !looked) {   // plugged in, or out
                looked = now;
                stage::drop_if(all, [&](const Pad &p) { return !sdl.GameControllerGetAttached(p.pad) && (sdl.GameControllerClose(p.pad), true); });
                for (int i = 0; i < sdl.NumJoysticks() && all.size() < 8; ++i) {
                    const int id = sdl.JoystickGetDeviceInstanceID(i);
                    if (!sdl.IsGameController(i) || std::any_of(all.begin(), all.end(), [&](const Pad &p) { return p.id == id; })) continue;
                    Pad p;
                    p.pad = sdl.GameControllerOpen(i), p.id = id;
                    if (!p.pad) continue;
                    const int t = sdl.GameControllerGetType(p.pad);   // 3 PS3, 4 PS4, 7 PS5; 5 Switch Pro, 11 to 13 Joy-Cons
                    p.kind = t == 3 || t == 4 || t == 7 ? kPlayStation : t == 5 || (t >= 11 && t <= 13) ? kNintendo : kXbox, p.letters = p.kind == kNintendo;
                    all.push_back(p);
                }
            }
            for (Pad &p : all) { const State s = sdl.look(p.pad); const unsigned r = said_by(p, s); said |= r, buttons |= s.down, ++there; if (r) kind = p.kind; }
        } else for (int i = 0; i < 4; ++i) { State s; if (plain.look(i, s)) { const unsigned r = said_by(all[static_cast<size_t>(i)], s); said |= r, buttons |= s.down, ++there; if (r) kind = kXbox; } }
        g_there = there, g_held = static_cast<int>(buttons);
        if (buttons | said) g_used_at = now;
        const bool front = in_front();
        const auto tell = [&](int b) { PostMessageW(g_tell, WM_APP + 21, static_cast<WPARAM>(b), kind); };
        for (int b = 0; b < kSaid && front; ++b) if ((said >> b & 1) && !(was >> b & 1)) { tell(b); if (b <= kRight) held_way = b, again = now + 380; }
        if (held_way >= 0 && (!(said >> held_way & 1) || !front)) held_way = -1;
        if (held_way >= 0 && now >= again) tell(held_way), again = now + 85;   // (held: on and on)
        was = said;
        Sleep(front ? there ? 8 : 40 : 120);
    }
    if (by_sdl) { for (const Pad &p : all) sdl.GameControllerClose(p.pad); sdl.Quit(); }
    g_there = g_held = 0;
}
static bool used() { return GetTickCount64() - g_used_at < 100; }   // now, or a moment ago
static void start(HWND w) {
    if (g_thread.joinable()) return;
    g_tell = w, g_end = false, g_thread = std::thread(run);
}
static void stop() {
    g_end = true;
    if (g_thread.joinable()) g_thread.join();
}
}  // namespace pads
