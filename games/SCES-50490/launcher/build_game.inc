// ---- building the game on the player's PC (the release carries no game code: Recomp Launcher's rule, and the engine's own)
// "FFX Recomp.exe --prepare --game=<disc image> [--data <folder>]" runs with no window and prints "progress <0..1> <text>" lines, as
// Recomp Launcher's prepare step asks; the launcher's own window runs the same command and shows those lines. Steps:
//   1  the program from the player's disc (SCES_504.90 to .94, SLPS_250.88: launcher.cpp kDiscs) -> <data>\build\work
//   2  the vector unit programs, rebuilt from pieces of that program (sdk\game\vu1.txt says where they are; no game bytes in it)
//   3  the translator (bin\eerecomp.exe, bin\vurecomp.exe)       -> <data>\build\gen (C++)
//   4  the C++ compiler that comes with the game (compiler\)     -> <data>\build\obj, then <data>\build\ps2run.exe with sdk\lib + sdk\obj
//   5  the programs the game loads from the disc (spells, summons...) compiled beforehand by that ps2run (PS2_EE_LIVE_PRETRANSLATE)
//      and before that the launcher's campsite, from the same disc (stage_run.inc): the game does not need it, so nothing stops when it cannot be made
// <data>\build\program.ok (after 4) and <data>\build\ok (after 5) hold the build's stamp: the same release, the same disc program and the
// same processor give the same stamp, and a run that finds it prints "progress 1 Already built". Each marker is removed before its
// step starts and written when it ends, so a build cut short never looks finished. Exit codes: kBuild* below.
enum BuildExit {
    kBuildOk = 0, kBuildWrongDisc = 2, kBuildMissing = 3, kBuildTranslate = 4, kBuildCompile = 5, kBuildLink = 6, kBuildPrepare = 7,
    kBuildNoAvx2 = 8, kBuildDisk = 9, kBuildNotBuilt = 10
};

static std::wstring g_data;  // <install>\recompdata, or --data / RECOMPLAUNCHER_DATA
static std::wstring build_dir() { return g_data + L"\\build"; }
static std::wstring cache_dir() { return g_data + L"\\cache\\ffx"; }    // ps2run's --game-dir: vu1, ee-live, vu1-live (left out of save copies)
static std::wstring saves_dir() { return g_data + L"\\savefiles"; }     // memory card, keys.ini, save states, logs
static std::wstring game_program() { return build_dir() + L"\\ps2run.exe"; }
static std::wstring compiler_exe() { return g_dir + L"\\compiler\\bin\\clang++.exe"; }

static unsigned crc32_of(const unsigned char *p, size_t n, unsigned crc = 0) {
    static unsigned table[256];
    if (!table[1])
        for (unsigned i = 0; i < 256; ++i) {
            unsigned c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// a file of the disc's top folder (ISO 9660), whole
static bool read_disc_file(const std::wstring &iso, const char *wanted, std::vector<unsigned char> &out) {
    HANDLE f = CreateFileW(iso.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    unsigned char pvd[2048];
    if (read_at(f, 16ull * 2048, pvd, sizeof pvd) && pvd[0] == 1 && std::memcmp(pvd + 1, "CD001", 5) == 0) {
        const unsigned root = le32(pvd + 156 + 2), root_bytes = le32(pvd + 156 + 10);
        std::vector<unsigned char> dir(root_bytes <= 64 * 2048 ? root_bytes : 0);
        if (!dir.empty() && read_at(f, static_cast<unsigned long long>(root) * 2048, dir.data(), root_bytes)) {
            const size_t wl = std::strlen(wanted);
            for (unsigned at = 0; at < root_bytes;) {
                const unsigned len = dir[at];
                if (len == 0) { at = (at / 2048 + 1) * 2048; continue; }
                if (at + len > root_bytes || len < 34) break;
                std::string name(reinterpret_cast<const char *>(&dir[at + 33]), dir[at + 32]);
                for (char &c : name) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
                if (name.compare(0, wl, wanted) == 0 && (name.size() == wl || name[wl] == ';')) {
                    const unsigned lba = le32(&dir[at + 2]), size = le32(&dir[at + 10]);
                    out.resize(size);
                    ok = size && read_at(f, static_cast<unsigned long long>(lba) * 2048, out.data(), size);
                    break;
                }
                at += len;
            }
        }
    }
    CloseHandle(f);
    return ok;
}

static bool write_bytes(const std::wstring &p, const void *data, size_t n) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(f, data, static_cast<DWORD>(n), &put, nullptr) && put == n;
    CloseHandle(f);
    return ok;
}
static void make_dirs(const std::wstring &p) {
    for (size_t i = 3; i <= p.size(); ++i)
        if (i == p.size() || p[i] == L'\\' || p[i] == L'/') CreateDirectoryW(p.substr(0, i).c_str(), nullptr);
}
static void remove_tree(const std::wstring &p) {
    if (!exists(p)) return;
    std::wstring from = p + L'\0';
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);
}
static std::vector<std::wstring> folders_in(const std::wstring &dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && std::wcscmp(fd.cFileName, L".") && std::wcscmp(fd.cFileName, L"..")) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}
static std::vector<std::wstring> files_in(const std::wstring &dir, const wchar_t *pattern) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

// ---- what the step prints: "progress 0.42 text" on stdout (Recomp Launcher, or the launcher window reading it), and a log
static HANDLE g_out = nullptr;
static FILE *g_build_log = nullptr;
// Under Wine (Recomp Launcher on Linux runs this program through Proton) a program with a window started with pipes gets its output
// (stdout) sent to /dev/null and only its errors (stderr) reach the launcher: the lines go to both there, so the setup screen shows them.
// On Windows only stdout, as before.
static bool under_wine() {
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return wine;
}
static void say(const std::string &line) {
    const std::string l = line + "\n";
    if (g_out && g_out != INVALID_HANDLE_VALUE) {
        DWORD put = 0;
        WriteFile(g_out, l.data(), static_cast<DWORD>(l.size()), &put, nullptr);
    }
    if (under_wine()) {
        // A program with a window gets no Windows handle for the output the Linux side gave it, so the lines are written straight to the
        // Unix process's own stdout (or stderr), the pipe Recomp Launcher reads, through Wine's \\?\unix\ paths (Tiago, Proton:
        // nothing of ours reached ~/.local/share/com.recomplauncher.app/game-output, the progress never showed).
        static const HANDLE unix_out = [] {
            for (const wchar_t *p : {L"\\\\?\\unix\\proc\\self\\fd\\1", L"\\\\?\\unix\\proc\\self\\fd\\2"}) {
                const HANDLE h = CreateFileW(p, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (h != INVALID_HANDLE_VALUE) return h;
            }
            return INVALID_HANDLE_VALUE;
        }();
        DWORD put = 0;
        if (unix_out != INVALID_HANDLE_VALUE) WriteFile(unix_out, l.data(), static_cast<DWORD>(l.size()), &put, nullptr);
        const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        if (err && err != INVALID_HANDLE_VALUE && err != g_out) WriteFile(err, l.data(), static_cast<DWORD>(l.size()), &put, nullptr);
    }
    if (g_build_log) { std::fprintf(g_build_log, "%s\n", line.c_str()); std::fflush(g_build_log); }
}
static void progress(double f, const std::wstring &text) {
    char head[32];
    std::snprintf(head, sizeof head, "progress %.3f ", f < 0 ? 0.0 : f > 1 ? 1.0 : f);
    say(head + to_utf8(text));
}
static void log_only(const std::string &line) { if (g_build_log) { std::fprintf(g_build_log, "%s\n", line.c_str()); std::fflush(g_build_log); } }

// Every process this step starts belongs to one job that ends them when the step ends (cancelled from the launcher window, or stopped).
static HANDLE build_job() {
    static HANDLE job = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (j) SetInformationJobObject(j, JobObjectExtendedLimitInformation, &info, sizeof info);
        return j;
    }();
    return job;
}

struct Proc { HANDLE process = nullptr; HANDLE out = nullptr; std::string text; };
// starts a program with its output (and errors) going to a pipe; the environment is this process's plus `env` ("NAME=value" pairs)
static bool start_proc(Proc &p, const std::wstring &exe, const std::wstring &args, const std::vector<std::wstring> &env = {}, bool low = true) {
    static std::mutex one;   // (one at a time: `env` is this process's own for a moment, and two threads would take each other's along)
    const std::lock_guard<std::mutex> l(one);
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE r = nullptr, w = nullptr;
    if (!CreatePipe(&r, &w, &sa, 1u << 20)) return false;   // (a megabyte: with a small one a program that says much waits for whoever reads it. The campsite's run says every change of the wind)
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    std::vector<std::pair<std::wstring, std::wstring>> saved;
    for (const std::wstring &e : env) {
        const size_t eq = e.find(L'=');
        const std::wstring name = e.substr(0, eq);
        wchar_t old[4096];
        const DWORD n = GetEnvironmentVariableW(name.c_str(), old, 4096);
        saved.push_back({name, n && n < 4096 ? std::wstring(old, n) : std::wstring(L"\x01")});
        SetEnvironmentVariableW(name.c_str(), e.substr(eq + 1).c_str());
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = w;
    si.hStdError = w;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::wstring line = L"\"" + exe + L"\" " + args;
    const BOOL ok = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | (low ? BELOW_NORMAL_PRIORITY_CLASS : 0),
                                   nullptr, g_dir.c_str(), &si, &pi);
    for (auto &[name, value] : saved) SetEnvironmentVariableW(name.c_str(), value == L"\x01" ? nullptr : value.c_str());
    CloseHandle(w);
    if (!ok) { CloseHandle(r); return false; }
    if (HANDLE job = build_job()) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    p.process = pi.hProcess;
    p.out = r;
    return true;
}
// reads what is there without waiting; true when the pipe has ended
static bool drain(Proc &p, const std::function<void(const std::string &)> &line_fn = nullptr) {
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(p.out, nullptr, 0, nullptr, &avail, nullptr)) return true;
        if (!avail) return false;
        char buf[8192];
        DWORD got = 0;
        if (!ReadFile(p.out, buf, avail < sizeof buf ? avail : sizeof buf, &got, nullptr) || !got) return true;
        p.text.append(buf, got);
        if (line_fn) {
            size_t nl;
            while ((nl = p.text.find('\n')) != std::string::npos) {
                std::string l = p.text.substr(0, nl);
                if (!l.empty() && l.back() == '\r') l.pop_back();
                line_fn(l);
                p.text.erase(0, nl + 1);
            }
        }
    }
}
static DWORD finish(Proc &p, const std::function<void(const std::string &)> &line_fn = nullptr) {
    for (;;) {
        const bool ended = drain(p, line_fn);
        if (WaitForSingleObject(p.process, ended ? INFINITE : 50) == WAIT_OBJECT_0) { drain(p, line_fn); break; }
    }
    if (line_fn && !p.text.empty()) { line_fn(p.text); p.text.clear(); }
    DWORD code = 1;
    GetExitCodeProcess(p.process, &code);
    CloseHandle(p.process);
    CloseHandle(p.out);
    p.process = p.out = nullptr;
    return code;
}
static DWORD run(const std::wstring &exe, const std::wstring &args, std::string &output, const std::vector<std::wstring> &env = {}) {
    Proc p;
    if (!start_proc(p, exe, args, env)) { output = "cannot start " + to_utf8(exe); return 9999; }
    const DWORD code = finish(p);
    output = p.text;
    return code;
}

static bool cpu_has_avx2() {
    int r[4];
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(0), "c"(0));
    if (r[0] < 7) return false;
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(1), "c"(0));
    const bool osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
    if (!osxsave || !avx) return false;
    unsigned lo, hi;
    __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    if ((lo & 6) != 6) return false;
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(7), "c"(0));
    return (r[1] >> 5) & 1;
}

static std::string trim_tail(const std::string &s, size_t keep = 1500) { return s.size() <= keep ? s : "..." + s.substr(s.size() - keep); }
static std::wstring q(const std::wstring &p) { return L"\"" + p + L"\""; }

// the build's stamp: this release (sdk\build_id: its version and a hash of the SDK), the disc's program, the processor
static std::string build_stamp(unsigned elf_crc) {
    std::string id = read_text(g_dir + L"\\sdk\\build_id");
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r' || id.back() == ' ')) id.pop_back();
    char tail[64];
    std::snprintf(tail, sizeof tail, " elf:%08X avx2", elf_crc);
    return id + tail;
}
static bool stamp_is(const std::wstring &marker, const std::string &stamp) {
    std::string s = read_text(marker);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return !stamp.empty() && s == stamp;
}

// The vector unit programs as the game puts them in VU1's 16 KiB of code memory: each one is pieces of the game's program, laid at an
// offset (sdk\game\vu1.txt: "<file> <offset> <crc32> <elf offset>:<bytes> ..."). The crc is of the whole 16 KiB image.
static int rebuild_vu_programs(const std::vector<unsigned char> &elf, const std::wstring &to, const std::wstring &sdk_game) {
    const std::string recipe = read_text((exists(sdk_game + L"\\vu1.txt") ? sdk_game : g_dir + L"\\sdk\\game") + L"\\vu1.txt");   // (a program that has them elsewhere brings its own)
    make_dirs(to);
    int made = 0;
    size_t at = 0;
    while (at < recipe.size()) {
        size_t nl = recipe.find('\n', at);
        if (nl == std::string::npos) nl = recipe.size();
        std::string line = recipe.substr(at, nl - at);
        at = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        char name[128];
        unsigned offset = 0, crc = 0;
        int used = 0;
        if (std::sscanf(line.c_str(), "%127s %x %x%n", name, &offset, &crc, &used) != 3) continue;
        std::vector<unsigned char> image(16384, 0);
        unsigned pos = offset;
        const char *p = line.c_str() + used;
        unsigned from = 0, bytes = 0;
        int n = 0;
        bool ok = true;
        while (std::sscanf(p, " %x:%u%n", &from, &bytes, &n) == 2) {
            p += n;
            if (static_cast<size_t>(from) + bytes > elf.size() || pos + bytes > image.size()) { ok = false; break; }
            std::memcpy(image.data() + pos, elf.data() + from, bytes);
            pos += bytes;
        }
        if (!ok || crc32_of(image.data(), image.size()) != crc) { log_only(std::string("vu program does not match: ") + name); return -1; }
        if (!write_bytes(to + L"\\" + from_utf8(name), image.data(), image.size())) return -1;
        ++made;
    }
    return made;
}

static DWORD jobs_for_compile() {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    DWORD cores = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 2;
    if (DWORD_PTR mine = 0, all = 0; GetProcessAffinityMask(GetCurrentProcess(), &mine, &all) && mine) {   // (only those it may use: whoever starts it on a few of them does not get a compiler for each of the others)
        DWORD n = 0;
        for (; mine; mine &= mine - 1) ++n;
        cores = std::min(cores, n);
    }
    MEMORYSTATUSEX ms{sizeof ms};
    GlobalMemoryStatusEx(&ms);
    const DWORD by_memory = static_cast<DWORD>(ms.ullTotalPhys / (1536ull << 20));  // about 1.5 GB for each compiler at -O3 on the big units
    DWORD jobs = std::min(cores, std::max<DWORD>(1, by_memory));
    return std::max<DWORD>(1, std::min<DWORD>(jobs, 32));
}

// The effects compiled beforehand are there: pretranslated3.mark and the libraries it counts beside it. A marker left alone (its
// libraries deleted by hand, or kept from an earlier copy of recompdata) made the step skip the effects, and the game then stopped
// for each effect the first time it appeared: it is removed, so the effects are compiled again (those still there are served).
static bool effects_compiled(const std::wstring &C) {
    const std::wstring dir = C + L"\\ee-live", mark = dir + L"\\pretranslated3.mark";
    const std::string text = read_text(mark);
    if (text.empty()) return false;
    unsigned programs = 0, stretches = 0, made = 0;
    std::sscanf(text.c_str(), "%u programs, %u stretches of code: %u translated", &programs, &stretches, &made);
    const std::size_t libraries = files_in(dir, L"*.dll").size();
    if (libraries >= std::max<std::size_t>(1, made / 2)) return true;
    log_only("pretranslated3.mark says " + std::to_string(made) + " libraries, " + std::to_string(libraries) + " are there: compiling the effects again");
    DeleteFileW(mark.c_str());
    return false;
}

// ---- another disc (another language, 2026-12-27): the program built for each of the last discs used is kept, with the effects compiled for it (they go together: ee_live.cpp's stamp has the
// program in it), in <data>\build\kept\<checksum of the disc's program>. Going back to one of them moves files and takes a second, instead of a build of minutes. About 540 MB each: the last
// two are kept, besides the one in use. One of another release is of no use any more.
static std::string stamp_in(const std::wstring &marker) {
    std::string s = read_text(marker);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}
static std::wstring kept_dir(const std::string &stamp) {
    const size_t at = stamp.find(" elf:");
    return at == std::string::npos || stamp.size() < at + 13 ? std::wstring() : build_dir() + L"\\kept\\" + from_utf8(stamp.substr(at + 5, 8));
}
// build\ gets the program of the disc 'wanted' (its stamp) when it was kept; the one there goes aside. True when it is there at the end.
static bool bring_program(const std::string &wanted, const std::vector<unsigned char> &elf, const std::wstring &sdk_game) {
    const std::wstring B = build_dir(), C = cache_dir(), K = B + L"\\kept", exe = game_program();
    const auto move = [](const std::wstring &from, const std::wstring &to) { return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0; };
    const size_t cut = wanted.find(" elf:");
    if (cut == std::string::npos) return false;
    const std::string release = wanted.substr(0, cut + 5), now = stamp_in(B + L"\\program.ok");
    const auto this_release = [&](const std::string &s) { return s.compare(0, release.size(), release) == 0; };
    if (now == wanted && exists(exe)) return true;
    if (this_release(now) && exists(exe)) {
        const std::wstring to = kept_dir(now);
        remove_tree(to), make_dirs(to);
        if (!move(exe, to + L"\\ps2run.exe")) { remove_tree(to); return false; }   // (it is running)
        if (exists(C + L"\\ee-live")) MoveFileExW((C + L"\\ee-live").c_str(), (to + L"\\ee-live").c_str(), 0);
        if (exists(B + L"\\ok")) move(B + L"\\ok", to + L"\\ok");
        DeleteFileW((B + L"\\program.ok").c_str());
        write_text(to + L"\\program.ok", now + "\n");   // (last: one cut short is not taken; its time says when it was put aside)
    }
    std::vector<std::pair<ULONGLONG, std::wstring>> others;
    for (const std::wstring &name : folders_in(K)) {
        const std::wstring d = K + L"\\" + name;
        const std::string s = stamp_in(d + L"\\program.ok");
        if (s == wanted) continue;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!this_release(s) || !GetFileAttributesExW((d + L"\\program.ok").c_str(), GetFileExInfoStandard, &a)) remove_tree(d);
        else others.push_back({(static_cast<ULONGLONG>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime, d});
    }
    std::sort(others.rbegin(), others.rend());
    for (size_t i = 2; i < others.size(); ++i) remove_tree(others[i].second);
    const std::wstring from = kept_dir(wanted);
    if (stamp_in(from + L"\\program.ok") != wanted || !exists(from + L"\\ps2run.exe")) return false;
    DeleteFileW((B + L"\\ok").c_str());
    DeleteFileW((B + L"\\program.ok").c_str());
    if (!move(from + L"\\ps2run.exe", exe)) return false;
    if (exists(from + L"\\ee-live")) {
        remove_tree(C + L"\\ee-live"), make_dirs(C);
        MoveFileExW((from + L"\\ee-live").c_str(), (C + L"\\ee-live").c_str(), 0);
    }
    remove_tree(C + L"\\vu1");
    if (rebuild_vu_programs(elf, C + L"\\vu1", sdk_game) < 0) return false;
    if (exists(from + L"\\ok")) move(from + L"\\ok", B + L"\\ok");
    write_text(B + L"\\program.ok", wanted + "\n");
    remove_tree(from);
    return true;
}

namespace campsite { static void make_now(const std::wstring &iso, const std::function<void(double)> &tell); }
// The whole step. Returns a BuildExit.
static int build_game(const std::wstring &iso, bool program_only = false, bool effects_too = false) {   // (effects_too: with program_only, the effects as well, and the program alone is enough if they fail)
    const std::wstring B = build_dir(), W = B + L"\\work", GEN = B + L"\\gen", OBJ = B + L"\\obj", C = cache_dir();
    make_dirs(B);
    g_build_log = _wfopen((B + L"\\build.log").c_str(), L"w");
    log_only("FFX Recomp: building the game. Disc: " + to_utf8(iso) + ", data: " + to_utf8(g_data));
    progress(0.0, T(L"Checking your disc", L"A verificar o disco"));
    const Disc *disc = disc_of(iso);
    if (!disc) {
        say(std::string("error ") + to_utf8(T(L"This disc image is not Final Fantasy X (Europe, SCES-50490 to SCES-50494, or International, SLPS-25088).",
                                                L"Esta imagem não é do Final Fantasy X (Europa, SCES-50490 a SCES-50494, ou International, SLPS-25088).")));
        return kBuildWrongDisc;
    }
    const std::wstring sdk_game = g_dir + L"\\sdk\\game" + disc->sdk;   // the entry points and patched instructions of this disc's program
    log_only(std::string("disc program: ") + disc->program);
    for (const wchar_t *need : {L"\\bin\\eerecomp.exe", L"\\bin\\vurecomp.exe", L"\\compiler\\bin\\clang++.exe", L"\\sdk\\build_id", L"\\sdk\\game\\entries.txt",
                                L"\\sdk\\game\\vu1.txt", L"\\sdk\\lib\\libps2runtime.a", L"\\bin\\SDL2.dll"})
        if (!exists(g_dir + need)) {
            say("error " + to_utf8(T(L"A file of the game is missing: ", L"Falta um ficheiro do jogo: ")) + to_utf8(need + 1) +
                to_utf8(T(L" (install it again)", L" (instala-o de novo)")));
            return kBuildMissing;
        }
    if (!cpu_has_avx2()) {
        say("error " + to_utf8(T(L"This processor has no AVX2: FFX Recomp needs a processor from about 2015 or later.",
                                 L"Este processador não tem AVX2: o FFX Recomp precisa de um processador de 2015 ou mais recente.")));
        return kBuildNoAvx2;
    }
    std::vector<unsigned char> elf;
    if (!read_disc_file(iso, disc->program, elf)) {
        say("error " + to_utf8(T(L"Could not read the game's program from the disc image.", L"Não foi possível ler o programa do jogo da imagem do disco.")));
        return kBuildWrongDisc;
    }
    const std::string stamp = build_stamp(crc32_of(elf.data(), elf.size()));
    log_only("stamp: " + stamp);
    const std::wstring program_ok = B + L"\\program.ok", all_ok = B + L"\\ok";
    if (!stamp_is(program_ok, stamp) && bring_program(stamp, elf, sdk_game)) log_only("a disc used before: its program was kept");
    if (stamp_is(all_ok, stamp) && exists(game_program()) && effects_compiled(cache_dir())) {
        progress(1.0, T(L"Already built", L"Já está compilado"));
        return kBuildOk;
    }
    ULARGE_INTEGER free_bytes{};
    if (GetDiskFreeSpaceExW(g_data.c_str(), &free_bytes, nullptr, nullptr) && free_bytes.QuadPart < (2ull << 30)) {
        say("error " + to_utf8(T(L"Not enough free space: the build needs about 2 GB on this drive.",
                                 L"Falta espaço livre: a compilação precisa de cerca de 2 GB neste disco.")));
        return kBuildDisk;
    }
    const std::wstring compiler_bin = g_dir + L"\\compiler\\bin";
    wchar_t path_now[32768];
    const DWORD pn = GetEnvironmentVariableW(L"PATH", path_now, 32768);
    const std::wstring tool_path = L"PATH=" + compiler_bin + L";" + std::wstring(path_now, pn < 32768 ? pn : 0);

    if (!(stamp_is(program_ok, stamp) && exists(game_program()))) {
        DeleteFileW(all_ok.c_str());
        DeleteFileW(program_ok.c_str());
        // 1 the program
        progress(0.01, T(L"Reading the game's program from your disc", L"A ler o programa do jogo do teu disco"));
        remove_tree(W);
        make_dirs(W);
        const std::wstring elf_path = W + L"\\" + from_utf8(disc->program);
        if (!write_bytes(elf_path, elf.data(), elf.size())) { say("error cannot write " + to_utf8(elf_path)); return kBuildDisk; }
        // 2 the vector unit programs
        progress(0.02, T(L"Vector unit programs", L"Programas das unidades vetoriais"));
        remove_tree(C + L"\\vu1");
        remove_tree(C + L"\\vu0");
        make_dirs(C + L"\\vu0");
        const int vu = rebuild_vu_programs(elf, C + L"\\vu1", sdk_game);
        if (vu < 0) {
            say("error " + to_utf8(T(L"The disc's program is not the one this release was made for.", L"O programa do disco não é o desta versão.")));
            return kBuildWrongDisc;
        }
        log_only(std::to_string(vu) + " vector unit programs");
        // 3 translation
        progress(0.03, T(L"Translating the game's code to C++", L"A traduzir o código do jogo para C++"));
        remove_tree(GEN);
        make_dirs(GEN);
        std::string out;
        // sdk\game\toggles.txt: instructions switched at run time (the 16:9 patch, on while the picture is 16:9)
        const std::wstring toggles = sdk_game + L"\\toggles.txt";
        const std::wstring toggle_arg = GetFileAttributesW(toggles.c_str()) != INVALID_FILE_ATTRIBUTES ? L" --toggles " + q(toggles) : L"";
        DWORD code = run(g_dir + L"\\bin\\eerecomp.exe", q(elf_path) + L" --entries " + q(sdk_game + L"\\entries.txt") + toggle_arg + L" --out " + q(GEN), out, {tool_path});
        log_only("eerecomp: " + trim_tail(out, 4000));
        if (code != 0) { say("error eerecomp " + std::to_string(code) + ": " + trim_tail(out, 600)); return kBuildTranslate; }
        progress(0.08, T(L"Translating the vector unit programs", L"A traduzir os programas das unidades vetoriais"));
        code = run(g_dir + L"\\bin\\vurecomp.exe", q(C + L"\\vu1") + L" " + q(GEN) + L" --vu0-dir " + q(C + L"\\vu0"), out, {tool_path});
        log_only("vurecomp: " + trim_tail(out, 4000));
        if (code != 0) { say("error vurecomp " + std::to_string(code) + ": " + trim_tail(out, 600)); return kBuildTranslate; }
        // 4 compiling, all processors (as many compilers as memory allows)
        remove_tree(OBJ);
        make_dirs(OBJ);
        const std::vector<std::wstring> units = files_in(GEN, L"*.cpp");
        const std::wstring flags = L"-mavx2 -ffp-contract=off -DNDEBUG -std=gnu++20 -Wno-unused-label -Wno-unused-variable -DPS2_GPU -I" + q(GEN) +
                                   L" -isystem " + q(g_dir + L"\\sdk\\include");
        const DWORD jobs = jobs_for_compile();
        log_only(std::to_string(units.size()) + " units, " + std::to_string(jobs) + " at a time");
        struct Unit { std::wstring name; int level = 0; Proc p; bool running = false; };
        std::vector<Unit> todo;
        for (const std::wstring &u : units) todo.push_back({u});
        size_t next = 0, done = 0;
        std::vector<size_t> running;
        const wchar_t *levels[] = {L"-O3", L"-O1", L"-O0"};
        wchar_t msg[160];
        while (done < todo.size()) {
            while (running.size() < jobs && next < todo.size()) {
                Unit &u = todo[next];
                const std::wstring obj = OBJ + L"\\" + u.name.substr(0, u.name.size() - 4) + L".o";
                if (!start_proc(u.p, compiler_exe(), std::wstring(levels[u.level]) + L" " + flags + L" -c " + q(GEN + L"\\" + u.name) + L" -o " + q(obj), {tool_path})) {
                    say("error cannot start the compiler");
                    return kBuildCompile;
                }
                running.push_back(next++);
            }
            bool any = false;
            for (size_t k = 0; k < running.size(); ++k) {
                Unit &u = todo[running[k]];
                drain(u.p);
                if (WaitForSingleObject(u.p.process, 0) != WAIT_OBJECT_0) continue;
                const DWORD c = finish(u.p);
                any = true;
                if (c != 0) {
                    log_only(to_utf8(u.name) + " at " + to_utf8(levels[u.level]) + ": code " + std::to_string(c) + "\n" + trim_tail(u.p.text, 3000));
                    // a compiler that crashes (not a real error in the code) gets the unit again, a step lower (scripts/build_units.sh)
                    const bool crashed = c >= 0xC0000000u || u.p.text.find("PLEASE submit") != std::string::npos || u.p.text.find("LLVM ERROR") != std::string::npos;
                    if (crashed && u.level < 2) {
                        ++u.level;
                        u.p = Proc{};
                        todo.push_back(u);
                        running.erase(running.begin() + static_cast<long>(k));
                        --k;
                        continue;
                    }
                    say("error " + to_utf8(T(L"The compiler stopped on ", L"O compilador parou em ")) + to_utf8(u.name) + ": " + trim_tail(u.p.text, 600));
                    return kBuildCompile;
                }
                u.p.text.clear();
                ++done;
                running.erase(running.begin() + static_cast<long>(k));
                --k;
            }
            if (any || done == 0) {
                swprintf(msg, 160, T(L"Compiling the game for this PC: %zu of %zu parts", L"A compilar o jogo para este PC: %zu de %zu partes"), done, units.size());
                progress(0.10 + 0.62 * static_cast<double>(done) / static_cast<double>(units.size() ? units.size() : 1), msg);
            }
            if (!any) Sleep(100);
        }
        // the game's program
        progress(0.73, T(L"Linking the game's program", L"A ligar o programa do jogo"));
        std::string rsp = "-mwindows -static-libgcc -static-libstdc++ -Wl,--stack,16777216 -O3 -mavx2 -ffp-contract=off -DNDEBUG\n";
        const auto add = [&](const std::wstring &f) {
            std::string s = to_utf8(f);
            for (char &c : s) if (c == '\\') c = '/';
            rsp += "\"" + s + "\"\n";
        };
        for (const std::wstring &o : files_in(g_dir + L"\\sdk\\obj", L"*.obj")) add(g_dir + L"\\sdk\\obj\\" + o);
        for (const std::wstring &o : files_in(OBJ, L"*.o")) add(OBJ + L"\\" + o);
        add(g_dir + L"\\sdk\\lib\\libps2runtime.a");
        rsp += "-lwinmm\n";
        add(g_dir + L"\\sdk\\lib\\libSDL2.dll.a");
        add(g_dir + L"\\sdk\\lib\\libwgpu_native.a");
        rsp += "-lws2_32\n-luserenv\n-lntdll\n-lsynchronization\n-lpthread\n-lm\n-lkernel32\n-luser32\n-lgdi32\n-lwinspool\n-lshell32\n-lole32\n-loleaut32\n-luuid\n"
               "-lcomdlg32\n-ladvapi32\n";
        const std::wstring tmp_exe = B + L"\\ps2run.new.exe";
        rsp += "-o\n";
        add(tmp_exe);
        write_text(B + L"\\link.rsp", rsp);
        DeleteFileW(tmp_exe.c_str());
        code = run(compiler_exe(), L"@" + q(B + L"\\link.rsp"), out, {tool_path});
        log_only("link: " + trim_tail(out, 4000));
        if (code != 0 || !exists(tmp_exe)) { say("error link " + std::to_string(code) + ": " + trim_tail(out, 600)); return kBuildLink; }
        DeleteFileW(game_program().c_str());
        if (!MoveFileW(tmp_exe.c_str(), game_program().c_str())) { say("error cannot write " + to_utf8(game_program())); return kBuildDisk; }
        for (const wchar_t *dll : {L"SDL2.dll", L"dxcompiler.dll", L"dxil.dll"})
            if (exists(g_dir + L"\\bin\\" + dll)) CopyFileW((g_dir + L"\\bin\\" + dll).c_str(), (B + L"\\" + dll).c_str(), FALSE);
        // what the build no longer needs (the program from the disc stays: a rebuild after an update reads it again from the disc anyway)
        remove_tree(OBJ);
        remove_tree(GEN);
        write_text(program_ok, stamp + "\n");
    }
    if (program_only && !effects_too) {  // the launcher's "Skip and play": the effects are compiled as they first appear
        progress(1.0, T(L"Ready to play", L"Pronto a jogar"));
        return kBuildOk;
    }
    campsite::make_now(iso, [](double f) { progress(0.73 + 0.05 * f, T(L"Taking the launcher's campsite from your disc", L"A tirar o acampamento do launcher do teu disco")); });
    // 5 the programs the game loads from the disc, compiled beforehand by the game's own program
    progress(0.78, T(L"Compiling the spells, summons and effects from your disc", L"A compilar as magias, invocações e efeitos do teu disco"));
    make_dirs(C);
    Proc p;
    const std::wstring args = L"--disc " + q(iso) + L" --game-dir " + q(C);
    if (!start_proc(p, game_program(), args,
                    {L"PS2_EE_LIVE=1", L"PS2_EE_LIVE_PRETRANSLATE=1", L"SDL_AUDIODRIVER=dummy", L"PS2_VU_CXX=" + compiler_exe(), tool_path})) {
        if (effects_too) return progress(1.0, T(L"Ready to play", L"Pronto a jogar")), kBuildOk;
        say("error cannot start " + to_utf8(game_program()));
        return kBuildPrepare;
    }
    unsigned last = ~0u;
    std::string tail;
    const DWORD code = finish(p, [&](const std::string &l) {
        tail += l + "\n";
        if (tail.size() > 6000) tail.erase(0, tail.size() - 6000);
        unsigned d = 0, t = 0;
        if (std::sscanf(l.c_str(), "[pretranslate] %u/%u", &d, &t) == 2 && t && d != last) {
            last = d;
            wchar_t m[160];
            swprintf(m, 160, T(L"Compiling the spells, summons and effects from your disc: %u of %u", L"A compilar as magias, invocações e efeitos do teu disco: %u de %u"), d, t);
            progress(0.78 + 0.22 * static_cast<double>(d) / static_cast<double>(t), m);
        }
    });
    log_only("pretranslate (code " + std::to_string(code) + "):\n" + tail);
    if (!exists(C + L"\\ee-live\\pretranslated3.mark")) {
        if (effects_too) return progress(1.0, T(L"Ready to play", L"Pronto a jogar")), kBuildOk;   // (the rest is made at the game's start)
        say("error " + to_utf8(T(L"Compiling the effects from the disc did not finish (see recompdata\\build\\build.log).",
                                 L"A compilação dos efeitos do disco não terminou (ver recompdata\\build\\build.log).")));
        return kBuildPrepare;
    }
    write_text(all_ok, stamp + "\n");
    progress(1.0, T(L"Ready to play", L"Pronto a jogar"));
    return kBuildOk;
}
