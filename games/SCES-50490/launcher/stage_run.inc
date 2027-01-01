// stage_run.inc: the launcher's campsite is taken from the player's own disc (stage.hpp says what is kept, assets\launcher\stage.txt where it is). Three runs of the player's own build of the game, unseen and
// silent, as fast as they go: from the start to just before the shot, kept as a save state; then, from two copies of that state with a few numbers changed, the held shot and the people. The game tells what it
// draws through a pipe (PS2_MID_KEEP), which is read as it comes: nothing large is written but the save states, and those go at the end. It is made once: while the game is built (build_game), or behind the
// open window where that was not done. Play stops it at once, and the next time it starts again. FFX_STAGE_LOG=1 (tests) keeps the working folder.
#include "stage_make.hpp"

namespace campsite {
static std::wstring folder() { return g_data + L"\\cache\\launcher"; }
static std::wstring file() { return folder() + L"\\stage.bin"; }
static std::wstring rules_path() { return g_dir + L"\\assets\\launcher\\stage.txt"; }
static std::atomic<bool> g_stop{false}, g_busy{false};
static std::atomic<int> g_share{0};        // how far it is, in thousandths
static std::thread g_thread;
static std::string g_log;
static bool g_held_up = false;              // the last run did not begin: something is in the way that may be gone in a moment. No failure

struct Change { bool runs[2]; unsigned at, bytes, crc; std::vector<unsigned char> to; };
struct Sound { std::string name; unsigned at, blocks, loop, crc, second; };
struct Take { unsigned long long from = 0, to = 0; };
struct Recipe {
    stage::Rules rules;
    unsigned long long start = 0, step = 0;
    int times = 1;
    unsigned script_bytes = 0, script_crc = 0, floats = 0, float_count = 0, float_crc = 0;
    std::vector<Change> changes;
    std::vector<int> look;
    std::vector<std::pair<int, double>> numbers;
    Take take[2];
    std::vector<Sound> sounds;
    std::vector<std::pair<std::string, bool>> voices;
};
static bool read_recipe(Recipe &r) {
    const std::string text = read_text(rules_path());
    if (text.empty() || !stage::read_rules(text, r.rules)) return false;
    std::istringstream all(text);
    std::string line;
    while (std::getline(all, line)) {
        std::istringstream in(line);
        std::string what, runs, more;
        if (!(in >> what) || what[0] == '#') continue;
        if (what == "start") in >> r.start >> r.step >> r.times;
        else if (what == "script") in >> r.script_bytes >> std::hex >> r.script_crc;
        else if (what == "set") {
            Change c{};
            in >> runs >> std::hex >> c.at >> std::dec >> c.bytes >> std::hex >> c.crc >> more;
            for (size_t i = 0; i + 1 < more.size(); i += 2) c.to.push_back(static_cast<unsigned char>(std::strtoul(more.substr(i, 2).c_str(), nullptr, 16)));
            c.runs[0] = runs.find('a') != std::string::npos, c.runs[1] = runs.find('b') != std::string::npos;
            if (c.to.size() != c.bytes) return false;
            r.changes.push_back(c);
        } else if (what == "floats") in >> std::hex >> r.floats >> std::dec >> r.float_count >> std::hex >> r.float_crc;
        else if (what == "look") { in >> runs; for (int i = 0; i < 8; ++i) { int k = -1; in >> k; r.look.push_back(k); } }
        else if (what == "number") { int k = 0; double v = 0; in >> runs >> k >> v; r.numbers.push_back({k, v}); }
        else if (what == "record") { Take t; in >> runs >> t.from >> t.to; r.take[runs == "b"] = t; }
        else if (what == "sample") { Sound s; in >> s.name >> std::hex >> s.at >> std::dec >> s.blocks >> s.loop >> std::hex >> s.crc >> s.second; r.sounds.push_back(s); }
        else if (what == "voice") { int g = 0; in >> more >> g; r.voices.push_back({more, g != 0}); }
        else continue;
        if (in.fail()) return false;
    }
    for (const int k : r.look) if (k < 0 || k >= static_cast<int>(r.float_count)) return false;
    return r.start && r.script_bytes && r.look.size() == 8 && r.take[0].to && r.take[1].to && !r.sounds.empty();
}

static void note(const std::string &line) { g_log += line + "\n"; }

struct Job { std::string name; std::wstring exe, disc, dir, compiler, wide, gpu; bool dx = false, hz60 = false; };
static Job job_for(const std::wstring &iso) {
    Job j;
    j.exe = game_program(), j.disc = iso, j.dir = cache_dir() + L"\\launcher-run", j.compiler = compiler_exe(), j.wide = rules_file(L"widescreen", L"rules.txt"), j.dx = g_set.api != 0;
    const Disc *d = disc_of(iso);
    j.hz60 = d && d->ntsc, j.name = d ? d->program : "";
    if (g_set.gpu > 0 && g_set.gpu <= static_cast<int>(cards().size())) j.gpu = cards()[static_cast<size_t>(g_set.gpu - 1)].name;
    return j;
}
// The game's program without a window: it draws on the graphics card and goes as fast as it can
static bool begin(Proc &p, const Job &j, const std::wstring &more, const std::vector<std::wstring> &env) {
    std::vector<std::wstring> all = {L"PS2_MODS=", L"PS2_MODS_DUMP=", L"PS2_TEX_OVERRIDE_DIR=", L"PS2_HD_SCENERY=0", L"PS2_HD_TEXTURES=0", L"PS2_FILM_HD=", L"PS2_SCALE=1", L"PS2_WINDOW_HIDDEN=1", L"SDL_AUDIODRIVER=dummy", L"PS2_EE_LIVE=1",
                                     L"PS2_PREPARE=0", L"PS2_CHEATS=", L"PS2_HOST_FLAG1=", L"PS2_HOST_FLAG2=", L"PS2_WIDE_HUD_TBP=3200-3FFF", L"PS2_WIDE_RULES=" + j.wide, L"PS2_VU_CXX=" + j.compiler, L"PS2_GPU_NAME=" + j.gpu,
                                     std::wstring(L"PS2_GPU_BACKEND=") + (j.dx ? L"dx12" : L"vulkan")};
    all.insert(all.end(), env.begin(), env.end());
    return start_proc(p, j.exe, L"--disc " + q(j.disc) + L" --widescreen" + (j.hz60 ? L" --ntsc" : L" --pal") + L" --game-dir " + q(cache_dir()) + L" --memcard " + q(j.dir + L"\\card.ps2") + L" --quick-dir " + q(j.dir) + L" --no-record " + more, all);
}
static void end(Proc &p, bool now) {
    if (now) TerminateProcess(p.process, 9);
    WaitForSingleObject(p.process, INFINITE);
    CloseHandle(p.process), CloseHandle(p.out);
    p = Proc{};
}

// ---- the save state: the game's memory as it is, somewhere near the beginning of the file, and later the sound chip's
static long long find_script(const std::vector<unsigned char> &state, const Recipe &r) {   // where in the file the event's script is, -1: nowhere. It lies on 16 bytes of the game's memory, whose place in the file is not known here
    const size_t n = r.script_bytes, end = std::min<size_t>(state.size(), 40u << 20);
    if (end < n + 16) return -1;
    const size_t usual = 0xB90300;   // (European discs: near there, after the head of the file)
    for (const auto &[from, to] : {std::pair<size_t, size_t>{usual, std::min(end, usual + 65536)}, {0, end}})
        for (size_t at = from; at + n <= to; ++at)
            if (state[at] == 'E' && state[at + 1] == 'V' && state[at + 2] == '0' && stage::crc_of(&state[at], n) == r.script_crc) return static_cast<long long>(at);
    return -1;
}
static bool change(std::vector<unsigned char> &state, long long script, const Recipe &r, int run) {
    const auto there = [&](unsigned at, unsigned n, unsigned crc) { return static_cast<size_t>(script) + at + n <= state.size() && stage::crc_of(&state[static_cast<size_t>(script) + at], n) == crc; };
    for (const Change &c : r.changes) {
        if (!c.runs[run]) continue;
        if (!there(c.at, c.bytes, c.crc)) return note("the script is another one at " + std::to_string(c.at)), false;
        std::memcpy(&state[static_cast<size_t>(script) + c.at], c.to.data(), c.bytes);
    }
    if (run != 1) return true;
    if (!there(r.floats, r.float_count * 4, r.float_crc)) return note("the script's numbers are others"), false;
    const auto place = [&](int i) { return &state[static_cast<size_t>(script) + r.floats + static_cast<size_t>(i) * 4]; };
    const auto get = [&](int i) { float v; std::memcpy(&v, place(r.look[static_cast<size_t>(i)]), 4); return static_cast<double>(v); };
    const auto put = [&](int i, double v) { const float f = static_cast<float>(v); std::memcpy(place(r.look[static_cast<size_t>(i)]), &f, 4); };
    // the camera goes round the place it looks at: so that it turns about its own place instead, the place it looks at moves
    const double deg = 3.14159265358979 / 180, pitch = get(4) * deg, away = get(5), yaw = get(6) * deg, turned = yaw - r.rules.around * deg, flat = away * std::cos(pitch), depth = get(7) * r.rules.wide;
    const double x = get(0) + flat * std::cos(yaw), z = get(1) + flat * std::sin(yaw);
    put(0, x - flat * std::cos(turned)), put(1, z - flat * std::sin(turned)), put(6, turned / deg), put(2, turned / deg), put(7, depth), put(3, depth);
    for (const auto &[k, v] : r.numbers) { const float f = static_cast<float>(v); std::memcpy(place(k), &f, 4); }
    return true;
}
// The sound chip's memory in the state: "spu2", how many 16-bit words, the words. A sample is where the rules say, or wherever else its bytes are
static bool take_samples(const std::vector<unsigned char> &state, const Recipe &r, stage::Stage &to) {
    static const unsigned char mark[8] = {'s', 'p', 'u', '2', 0, 0, 0, 0};
    const auto at = std::search(state.begin(), state.end(), mark, mark + 8);
    if (state.end() - at < 12) return note("no sound memory in the save state"), false;
    const size_t bytes = static_cast<size_t>(le32(&*at + 8)) * 2;
    if (static_cast<size_t>(state.end() - at) < 12 + bytes) return note("the sound memory is cut short"), false;
    const unsigned char *ram = &*at + 12;
    for (const Sound &s : r.sounds) {
        const size_t n = s.blocks * size_t{16};
        const auto is = [&](size_t k) { return k + n <= bytes && stage::crc_of(ram + k + 16, 16) == s.second && stage::crc_of(ram + k, n) == s.crc; };
        size_t k = s.at * size_t{2};
        if (!is(k)) for (k = 0; k < bytes && !is(k); k += 16) {}
        if (k >= bytes) { note("sample " + s.name + " was not found"); continue; }
        to.samples[s.name] = {s.loop, std::vector<stage::u8>(ram + k, ram + k + n)};
    }
    return !to.samples.empty();
}
// The wind's voices from what the engine says of them (PS2_TRACE_SPU2=voices): each one's pitch and loudness as they are changed, taken every fifth of a second
struct Voice { std::string sample; bool gust = false; struct Set { double at; int what, value; }; std::vector<Set> sets; double began = -1; };
static void wind_from(const std::string &text, const Recipe &r, const std::vector<Sound> &where, double seconds, stage::Stage &to) {
    std::map<unsigned, std::vector<Voice::Set>> sets;
    std::map<unsigned, unsigned> sample;
    double last = 0;
    for (size_t at = 0; at < text.size();) {
        const size_t nl = std::min(text.find('\n', at), text.size());
        double t = 0;
        int core = 0, value = 0;
        unsigned voice = 0, ssa = 0;
        char what[8] = "";
        const std::string line = text.compare(at, 7, "[voice]") == 0 ? text.substr(at, nl - at) : std::string();   // (sscanf looks for the end of what it is given: never the whole text)
        if (!line.empty() && std::sscanf(line.c_str(), "[voice] %lf s core %d voice %u %7s %d ssa 0x%x", &t, &core, &voice, what, &value, &ssa) == 6 && core == 1)
            sets[voice].push_back({t, what[0] == 'l' ? 1 : what[0] == 'r' ? 2 : 0, value}), sample[voice] = ssa, last = std::max(last, t);
        at = nl + 1;
    }
    const double from = std::max(0.0, last - seconds);
    for (const auto &[voice, list] : sets) {
        const auto s = std::find_if(where.begin(), where.end(), [&, ssa = sample[voice]](const Sound &e) { return e.at == ssa; });
        if (s == where.end() || !to.samples.count(s->name)) continue;
        const auto v = std::find_if(r.voices.begin(), r.voices.end(), [&](const auto &e) { return e.first == s->name; });
        if (v == r.voices.end()) continue;
        stage::Curve c{s->name, static_cast<stage::u8>(v->second), {}};
        double now[3] = {};
        size_t i = 0;
        for (double t = from; t <= last; t += .2) {
            for (; i < list.size() && list[i].at <= t; ++i) now[list[i].what] = list[i].value;
            for (const double x : {t - from, now[0] / 4096, std::fabs(now[1]), std::fabs(now[2])}) c.points.push_back(static_cast<float>(x));
        }
        if (c.points.size() >= 40) to.wind.push_back(std::move(c));
    }
    note("wind: " + std::to_string(to.wind.size()) + " voices over " + std::to_string(last - from) + " s");
}

// One run whose pictures are read as they come. each: takes one, false: that is enough
static bool watch(const Job &j, const std::wstring &state, const Take &take, const std::wstring &textures, std::string *said, const std::function<bool(const stage::Picture &)> &each) {
    const std::wstring pipe = L"\\\\.\\pipe\\ffx-recomp-stage-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const HANDLE in = CreateNamedPipeW(pipe.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 8u << 20, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return note("no pipe"), false;
    OVERLAPPED over{};
    over.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Proc p;
    std::vector<std::wstring> env = {L"PS2_MID=60", L"PS2_MID_CLOCK=frames", L"PS2_THREADS=1", L"PS2_MID_KEEP=" + pipe + L";" + std::to_wstring(take.from) + L"-" + std::to_wstring(take.to), L"PS2_MID_KEEP_TEX=" + textures};
    if (said) env.push_back(L"PS2_TRACE_SPU2=voices");
    bool ok = begin(p, j, L"--load-state " + q(state) + L" --frames " + std::to_wstring(take.to + 4), env);
    if (ok) {
        // what the program says is read by a thread of its own: a full pipe would stop it
        std::atomic<bool> done{false};
        std::thread ears([&] {
            while (!done && !drain(p)) {
                if (!said && p.text.size() > 65536) p.text.erase(0, p.text.size() - 32768);
                Sleep(15);
            }
        });
        const auto wait = [&](DWORD &got) {   // for the pipe, or the end of the program
            for (ULONGLONG began = GetTickCount64();;) {
                const HANDLE both[2] = {over.hEvent, p.process};
                const DWORD w = WaitForMultipleObjects(2, both, FALSE, 200);
                if (w == WAIT_OBJECT_0) return GetOverlappedResult(in, &over, &got, FALSE) != 0;
                if (g_stop || w == WAIT_OBJECT_0 + 1 || GetTickCount64() - began > 240000) {
                    if (w == WAIT_OBJECT_0 + 1 && GetOverlappedResult(in, &over, &got, FALSE)) return true;
                    CancelIoEx(in, &over), GetOverlappedResult(in, &over, &got, TRUE);
                    return false;
                }
            }
        };
        DWORD got = 0;
        bool open = ConnectNamedPipe(in, &over) != 0 || GetLastError() == ERROR_PIPE_CONNECTED;
        if (!open && GetLastError() == ERROR_IO_PENDING) open = wait(got);
        const stage::Source from = [&](void *to, std::size_t n) {
            for (unsigned char *at = static_cast<unsigned char *>(to); n;) {
                const DWORD ask = static_cast<DWORD>(std::min<std::size_t>(n, 4u << 20));
                got = 0;
                ResetEvent(over.hEvent);
                if (!ReadFile(in, at, ask, &got, &over) && (GetLastError() != ERROR_IO_PENDING || !wait(got))) return false;
                if (!got) return false;
                at += got, n -= got;
            }
            return true;
        };
        stage::Picture picture;
        int n = 0;
        wchar_t copy[MAX_PATH];   // (tests: FFX_STAGE_KEEP=<folder>: the recordings too, a.bin and b.bin: gigabytes)
        std::FILE *const kept = GetEnvironmentVariableW(L"FFX_STAGE_KEEP", copy, MAX_PATH) ? _wfopen((std::wstring(copy) + (said ? L"\\a.bin" : L"\\b.bin")).c_str(), L"wb") : nullptr;
        const stage::Source both = [&](void *to, std::size_t bytes) { return from(to, bytes) && (!kept || std::fwrite(to, 1, bytes, kept) == bytes); };
        while (open && !g_stop && stage::next_picture(both, picture)) if (++n, !each(picture)) break;
        if (kept) std::fclose(kept);
        TerminateProcess(p.process, 9), WaitForSingleObject(p.process, INFINITE);
        done = true, ears.join();
        drain(p);
        note(std::to_string(n) + " pictures" + (open ? "" : ", the program never opened the pipe"));
        if (said) *said = p.text;
        if (n < 10) note(p.text.size() > 3000 ? p.text.substr(p.text.size() - 3000) : p.text), ok = false;
        CloseHandle(p.process), CloseHandle(p.out);
    } else note("the game's program could not be started");
    CloseHandle(in), CloseHandle(over.hEvent);
    return ok && !g_stop;
}
static bool read_all(const std::wstring &path, std::vector<unsigned char> &to) {
    std::FILE *f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END);
    const long long n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    to.resize(n > 0 && n < (512ll << 20) ? static_cast<size_t>(n) : 0);
    const bool ok = !to.empty() && std::fread(to.data(), 1, to.size(), f) == to.size();
    std::fclose(f);
    return ok;
}
// Two launchers from the same folder: only one of them makes it, the other one waits for it (they would clear each other's working folder away)
class OnlyOne {
public:
    explicit OnlyOne(const std::wstring &dir) {
        std::wstring name;
        for (const wchar_t c : dir) name += static_cast<wchar_t>(std::towlower(c));
        const std::string bytes = to_utf8(name);
        held = CreateMutexW(nullptr, FALSE, (L"Local\\FFXRecompCampsite" + std::to_wstring(crc32_of(reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size()))).c_str());
        const DWORD w = held ? WaitForSingleObject(held, 0) : WAIT_FAILED;
        mine = !held || w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
    }
    ~OnlyOne() { if (held) { if (mine) ReleaseMutex(held); CloseHandle(held); } }
    OnlyOne(const OnlyOne &) = delete;
    OnlyOne &operator=(const OnlyOne &) = delete;
    explicit operator bool() const { return mine; }
private:
    HANDLE held = nullptr;
    bool mine = false;
};
// What stands in the way before anything is tried; empty: nothing
static std::string in_the_way(const Job &j) {
    Recipe r;
    if (!read_recipe(r)) return "assets\\launcher\\stage.txt cannot be read";
    make_dirs(j.dir), make_dirs(folder());
    for (const std::wstring &d : {j.dir, folder()}) {
        const HANDLE f = CreateFileW((d + L"\\.try").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (f == INVALID_HANDLE_VALUE) return "nothing can be written to " + to_utf8(d);
        CloseHandle(f);
    }
    ULARGE_INTEGER room{};
    if (GetDiskFreeSpaceExW(j.dir.c_str(), &room, nullptr, nullptr) && room.QuadPart < (512ull << 20)) return "less than 512 MB are free";
    return {};
}
// Everything. tell: how far, 0 to 1. False: it did not work (g_log says why), it was stopped, or it did not begin (g_held_up)
static bool make(const Job &j, const std::function<void(double)> &tell) {
    const ULONGLONG began = GetTickCount64();
    const OnlyOne only(j.dir);
    g_held_up = true;
    if (!only) return note("another launcher is making it"), false;
    if (const std::string why = in_the_way(j); !why.empty()) return note(why), false;
    g_held_up = false;
    const auto took = [&] { return " (" + std::to_string((GetTickCount64() - began) / 1000.0).substr(0, 5) + " s)"; };
    Recipe r;
    if (!read_recipe(r)) return false;
    remove_tree(j.dir);
    make_dirs(j.dir + L"\\tex"), make_dirs(folder());
    struct Clean { std::wstring dir; ~Clean() { wchar_t keep[4]; if (!GetEnvironmentVariableW(L"FFX_STAGE_LOG", keep, 4)) remove_tree(dir); } } clean{j.dir};
    tell(0);
    std::vector<unsigned char> state;
    std::wstring from;
    long long script = -1;
    for (int k = 0; k < r.times && script < 0 && !g_stop; ++k) {
        const std::wstring frame = std::to_wstring(r.start + r.step * static_cast<unsigned>(k)), to = j.dir + L"\\start" + std::to_wstring(k) + L".state";
        Proc p;
        if (!begin(p, j, (from.empty() ? std::wstring() : L"--load-state " + q(from) + L" ") + L"--save-state " + q(frame + L":" + to) + L" --frames " + std::to_wstring(r.start + r.step * static_cast<unsigned>(k) + 3), {})) return note("the game's program could not be started"), false;
        const ULONGLONG since = GetTickCount64();
        while (WaitForSingleObject(p.process, 50) != WAIT_OBJECT_0) {
            drain(p);
            // (it can take long before anything happens: the game opens every compiled effect at its start, and a virus scanner looks at each of the 500 the first time)
            if (g_stop || GetTickCount64() - since > 300000) { const std::string said = p.text; end(p, true); return note(g_stop ? "stopped on the way to the scene" : "it was not at the scene after five minutes. The game said last:\n" + (said.size() > 3000 ? said.substr(said.size() - 3000) : said)), false; }
            tell(std::min(.3, static_cast<double>(GetTickCount64() - since) / 60000 * .3));
        }
        drain(p);
        const std::string said = p.text;
        end(p, false);
        if (!read_all(to, state)) return note("no save state was made\n" + (said.size() > 3000 ? said.substr(said.size() - 3000) : said)), false;
        script = find_script(state, r), from = to;
        if (script < 0) note("vblank " + to_utf8(frame) + ": the event is not there yet");
    }
    if (script < 0) return note("the event was not found"), false;
    note("at the scene" + took());
    stage::Stage s;
    if (!take_samples(state, r, s)) return false;
    const std::wstring textures = j.dir + L"\\tex";
    stage::Maker maker(r.rules, [&](unsigned name, stage::Texture &t) {
        wchar_t file[24];
        std::swprintf(file, 24, L"\\%08x.tex", name);
        std::vector<unsigned char> b;
        if (!read_all(textures + file, b) || b.size() < 8) return false;
        t.name = name, t.w = le32(&b[0]), t.h = le32(&b[4]);
        t.rgba.assign(b.begin() + 8, b.end());
        return true;
    });
    int last = 0;
    for (const auto &person : r.rules.people) last = std::max(last, person.to + 1);
    for (int run = 0; run < 2; ++run) {
        std::vector<unsigned char> changed = state;
        const std::wstring to = j.dir + (run ? L"\\b.state" : L"\\a.state");
        if (!change(changed, script, r, run) || !write_bytes(to, changed.data(), changed.size())) return false;
        std::vector<unsigned char>().swap(changed);
        std::string said;
        const double base = run ? .65 : .3;
        if (!watch(j, to, r.take[run], textures, run ? nullptr : &said, [&](const stage::Picture &p) {
                run ? maker.add_seated(p) : maker.add_held(p);
                const int n = run ? maker.seated() : maker.held(), all = run ? last : r.rules.pictures;
                tell(base + .33 * n / all);
                return n < all;
            })) return false;
        if (!run) wind_from(said, r, r.sounds, 32, s);
        DeleteFileW(to.c_str());
        note(std::string(run ? "the people" : "the held shot") + took());
    }
    const bool ok = maker.finish(s);
    note(maker.told + (ok ? "" : "FAILED: " + maker.why));
    if (!ok) return false;
    s.made_from = to_utf8(version_text()) + " " + j.name;
    const std::wstring part = file() + L".part";
    std::FILE *f = _wfopen(part.c_str(), L"wb");
    const bool written = f && stage::write(f, s);
    if (f) std::fclose(f);
    if (!written || !MoveFileExW(part.c_str(), file().c_str(), MOVEFILE_REPLACE_EXISTING)) return DeleteFileW(part.c_str()), note("it could not be written"), false;
    DeleteFileW((folder() + L"\\again").c_str());
    note("done" + took());
    tell(1);
    return true;
}
static void write_log() {
    make_dirs(saves_dir() + L"\\logs");
    write_text(saves_dir() + L"\\logs\\launcher_scene.log", g_log);
}
static bool there_now() {   // it is made, and in the form this launcher reads
    std::FILE *f = _wfopen(file().c_str(), L"rb");
    if (!f) return false;
    unsigned char head[12] = {};
    const bool ok = std::fread(head, 1, 12, f) == 12 && !std::memcmp(head, stage::kMark, 8) && le32(head + 8) == stage::kVersion;
    std::fclose(f);
    return ok;
}
static bool there() { static Known<bool> k; return k.get([] { return there_now(); }); }   // (asked for every picture as long as there is none)
static std::string disc_name(const std::wstring &iso) { const Disc *d = disc_of(iso); return d ? d->program : ""; }
// It did not work: that can be the PC's fault of the moment (no memory on the card, a virus scanner, too much to do), so it is tried again at a later start, each time after twice as many of them: the next one,
// the second, the fourth, at most the 64th. Another release, another disc or another stage.txt: at once. launcher.ini "scene_failed": how often it failed, how many starts it is left out yet, and what it was tried with
struct Failed { int times = 0, starts = 0; };
static std::string tried_with(const std::wstring &iso) {
    std::string id = read_text(g_dir + L"\\sdk\\build_id") + "/" + disc_name(iso) + "/";
    const std::string rules = read_text(rules_path());
    char crc[12];
    std::snprintf(crc, sizeof crc, "%08x", crc32_of(reinterpret_cast<const unsigned char *>(rules.data()), rules.size()));
    id += crc;
    for (char &c : id) if (static_cast<unsigned char>(c) <= ' ') c = '_';
    return id;
}
static Failed failed_so_far(const std::string &with) {
    std::string v;
    Failed f;
    int at = 0;
    if (!ini_get_raw(read_text(launcher_ini()), "scene_failed", v) || std::sscanf(v.c_str(), "%d %d %n", &f.times, &f.starts, &at) != 2 || !at || v.compare(static_cast<size_t>(at), std::string::npos, with)) return {};
    return {std::clamp(f.times, 0, 1000), std::clamp(f.starts, 0, 64)};
}
static void keep_failed(const Failed &f, const std::string &with) { write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "scene_failed", "scene_failed = " + std::to_string(f.times) + " " + std::to_string(f.starts) + " " + with)); }
static std::string g_failed_here;   // ... with these in this start of the launcher: not tried again before the next one, also where nothing can be written down
static void failed(const std::string &with) {
    Failed f = failed_so_far(with);
    ++f.times, f.starts = 1 << std::min(f.times - 1, 6);
    keep_failed(f, with);
}
static void another_start() {   // the launcher's window opens: one start less to wait
    if (g_disc.empty() && g_iso.empty()) return;
    const std::string with = tried_with(disc_arg());
    if (Failed f = failed_so_far(with); f.starts > 0) --f.starts, keep_failed(f, with);
}
static void damaged() {   // the file was made and could not be read, now for the second time: its place on the disk is bad, or the memory
    static int times = 0;
    if (++times > 1) g_failed_here = tried_with(disc_arg()), failed(g_failed_here);
}

// "Compile again": it is made anew too, also where it did not work before. The one that is there stays until then
static std::wstring again_mark() { return folder() + L"\\again"; }
static void forget() { make_dirs(folder()), write_text(again_mark(), "1\n"), write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "scene_failed", "scene_failed = 0")), g_failed_here.clear(); }
static std::string made_of() {   // the disc it was made from; empty: one of the first launchers with a campsite did not write it down
    const std::string head = [] { std::string h(200, 0); std::FILE *f = _wfopen(file().c_str(), L"rb"); if (f) h.resize(std::fread(h.data(), 1, 200, f)), std::fclose(f); else h.clear(); return h; }();
    if (head.size() < 16) return {};
    const std::string from = head.substr(16, std::min<size_t>(le32(reinterpret_cast<const unsigned char *>(head.data()) + 12), head.size() - 16));
    const size_t gap = from.find(' ');
    return gap == std::string::npos ? std::string() : from.substr(gap + 1);
}

// As a part of building the game (build_game.inc), in its own process
static void make_now(const std::wstring &iso, const std::function<void(double)> &tell) {
    if (there_now() && made_of() == disc_name(iso) && !exists(again_mark())) return;   // (each disc its own: it is the same scene, but everything here comes from the disc in use)
    const std::string with = tried_with(iso);
    if (failed_so_far(with).starts > 0) return;
    g_log.clear();
    if (!make(job_for(iso), tell) && !g_held_up) failed(with);
    write_log();
}
static void tell_window() { if (g_win) PostMessageW(g_win, WM_APP + 10, 0, 0); }
static std::atomic<bool> g_try_again{false};
static void start() {   // behind the open window
    if (!g_busy && g_try_again.exchange(false)) g_failed_here.clear();
    static ULONGLONG looked = 0;
    static std::string told;
    if (g_busy || there() || GetTickCount64() - looked < 3000) return;
    looked = GetTickCount64();
    const std::string with = tried_with(disc_arg());
    if (with == g_failed_here || failed_so_far(with).starts > 0 || !program_built()) return;
    const Job job = job_for(disc_arg());
    if (const std::string why = !OnlyOne(job.dir) ? "another launcher is making it" : in_the_way(job); !why.empty()) {   // (looked at again in three seconds)
        if (why != told) told = g_log = why + "\n", told.pop_back(), write_log();
        return;
    }
    told.clear();
    if (g_thread.joinable()) g_thread.join();
    g_stop = false, g_busy = true, g_share = 0, g_failed_here = with;   // (taken back when it is there, or was only stopped)
    g_thread = std::thread([j = job, with] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        g_log.clear();
        int told = -1;
        const bool ok = make(j, [&](double f) {
            g_share = static_cast<int>(f * 1000);
            if (g_share / 10 != told) told = g_share / 10, tell_window();
        });
        const bool again = ok || g_stop || g_held_up;
        if (!again) failed(with);
        write_log();
        g_try_again = again, ++g_files, g_busy = false;
        tell_window();
    });
}
static void stop() {   // before the game starts or is built, and at the end
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    g_busy = false;
}
}  // namespace campsite
