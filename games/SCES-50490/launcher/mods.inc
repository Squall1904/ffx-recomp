// mods.inc: the Mods tab (27/12). A mod is a folder of pictures in "mods", beside this program; each picture has the name PCSX2 gives the texture it takes the place of, so the texture packs made for that emulator
// work as they are. The game only gets the list of those that are on (PS2_MODS; gpu.cpp load_mods): what changes is what is drawn, never the game itself or its saves. Nothing is on until the player switches
// Mods on (keys.ini "mods", the quick menu's line too); then every folder there is a mod that is on, but for those switched off one by one (launcher.ini "mods_off"). Of two with a picture for the same texture,
// the one higher in the list is used. The folder is read again while the tab is open. mod.ini (name, author, about) is for who wants to say more than the folder's name does.
struct Mod {
    std::wstring folder, name, by, about, under;   // under: what its row says below the name
    int pictures = 0, other = 0;                   // the pictures with such a name, and those without
    bool on = true;
};
static std::vector<Mod> g_mods;
static const int kMostPictures = 20000;
static std::wstring mods_dir() { return g_dir + L"\\mods"; }
static bool picture_name(const wchar_t *file, bool &known) {   // a .png or a .dds; known: "<texture>[-<palette>][-r<region>]-<format>", all in hexadecimal (gpu.cpp parse_pcsx_name)
    const wchar_t *const dot = std::wcsrchr(file, L'.');
    if (!dot || (_wcsicmp(dot, L".png") && _wcsicmp(dot, L".dds"))) return false;
    std::vector<std::wstring> part(1);
    for (const wchar_t *p = file; p < dot; ++p)
        if (*p == L'-') part.emplace_back();
        else part.back() += static_cast<wchar_t>(std::towlower(*p));
    const auto hex = [](const std::wstring &s, size_t most, const wchar_t *digits = L"0123456789abcdef") { return !s.empty() && s.size() <= most && s.find_first_not_of(digits) == std::wstring::npos; };
    known = part.size() >= 2 && part.size() <= 4 && hex(part.front(), 16) && hex(part.back(), 8);
    for (size_t i = 1; known && i + 1 < part.size(); ++i) known = part[i][0] == L'r' ? hex(part[i].substr(1), 20, L"0123456789abcdefx") : i == 1 && hex(part[i], 16);
    return true;
}
static void count_pictures(const std::wstring &dir, Mod &m, int depth) {
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        bool known = false;
        if (!std::wcscmp(fd.cFileName, L".") || !std::wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 8 && _wcsicmp(fd.cFileName, L"dumps")) count_pictures(dir + L"\\" + fd.cFileName, m, depth + 1);   // (dumps: what PCSX2 took out of the game)
        } else if (picture_name(fd.cFileName, known)) ++(known ? m.pictures : m.other);
    } while (m.pictures < kMostPictures && FindNextFileW(h, &fd));
    FindClose(h);
}
// The mods there are, in the order of their folders' names. true: not as they were (a folder came, went or changed)
static bool read_mods() {
    std::vector<Mod> now;
    std::string raw;
    ini_get_raw(read_text(launcher_ini()), "mods_off", raw);
    const std::wstring off = L"|" + from_utf8(raw) + L"|";
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((mods_dir() + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.' || (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
            Mod m;
            m.folder = m.name = fd.cFileName;
            const std::wstring dir = mods_dir() + L"\\" + m.folder;
            const std::string said = read_text(dir + L"\\mod.ini").substr(0, 8192);
            const auto line = [&](const char *key, std::wstring &to, size_t most) {
                std::string v;
                if (ini_get_raw(said, key, v) && !v.empty()) to = from_utf8(v).substr(0, most);
            };
            line("name", m.name, 80), line("author", m.by, 60), line("about", m.about, 400);
            m.on = off.find(L"|" + m.folder + L"|") == std::wstring::npos;
            count_pictures(dir, m, 0);
            now.push_back(std::move(m));
        } while (now.size() < 200 && FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(now.begin(), now.end(), [](const Mod &a, const Mod &b) { return _wcsicmp(a.folder.c_str(), b.folder.c_str()) < 0; });
    const bool same = g_mods_read && now.size() == g_mods.size() && std::equal(now.begin(), now.end(), g_mods.begin(), [](const Mod &a, const Mod &b) {
        return a.folder == b.folder && a.name == b.name && a.by == b.by && a.about == b.about && a.pictures == b.pictures && a.other == b.other && a.on == b.on; });
    g_mods_read = true, g_mods_heavy = false;
    for (const Mod &m : now) g_mods_heavy = g_mods_heavy || m.pictures + m.other > 2000;
    if (same) return false;
    g_mods = std::move(now);
    return true;
}
static std::string mods_off_line() {
    std::wstring off;
    for (const Mod &m : g_mods)
        if (!m.on) off += (off.empty() ? L"" : L"|") + m.folder;
    return "mods_off = " + to_utf8(off);
}
static int mods_on() {   // how many the game would start with
    if (!g_set.mods) return 0;
    if (!g_mods_read) read_mods();
    int n = 0;
    for (const Mod &m : g_mods) n += m.on && m.pictures ? 1 : 0;
    return n;
}
static std::wstring mods_list() {   // their folders, the first one's pictures over the next one's (PS2_MODS)
    std::wstring all;
    if (g_set.mods) {
        read_mods();
        for (const Mod &m : g_mods)
            if (m.on && m.pictures && all.size() < 30000) all += (all.empty() ? L"" : L"|") + mods_dir() + L"\\" + m.folder;
    }
    return all;
}
static std::wstring pictures_text(int n) { return n == 1 ? std::wstring(T(L"1 picture", L"1 imagem")) : std::to_wstring(n) + (n >= kMostPictures ? L"+" : L"") + T(L" pictures", L" imagens"); }
static const wchar_t *mod_under(Mod &m) {
    if (!m.pictures) return T(L"No pictures this game can use", L"Não tem imagens que este jogo possa usar");
    keep_text(m.under, (m.by.empty() ? std::wstring() : T(L"by ", L"de ") + m.by + L"  \u00b7  ") + pictures_text(m.pictures));
    return m.under.c_str();
}
static const wchar_t *mods_under() {
    static std::wstring s;
    const int all = static_cast<int>(g_mods.size());
    if (!all) return T(L"None yet. Each mod goes in its own folder", L"Ainda não há nenhum. Cada mod vai numa pasta só dele");
    int on = 0;
    for (const Mod &m : g_mods) on += m.on ? 1 : 0;
    wchar_t t[120];
    std::swprintf(t, 120, T(L"%d of %d on", L"%d de %d ligados"), on, all);
    keep_text(s, t);
    return s.c_str();
}
static void open_mods_folder() {
    CreateDirectoryW(mods_dir().c_str(), nullptr);
    ShellExecuteW(g_win, L"open", mods_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
