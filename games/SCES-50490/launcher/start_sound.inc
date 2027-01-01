// start_sound.inc: the sound of Play. FINAL FANTASY X/X-2 HD Remaster has a launcher of its own with a sound for the start of the game; a player who has it in their Steam library hears that one, read from there
// each time (nothing is copied, and it never comes with this launcher). Everybody else hears one made from their disc (sound.hpp). Its archives are lists of files in packed blocks of 64 KB.
namespace start_sound {
// The packing of a zlib stream (RFC 1950 and 1951), undone. False: it is not one, or does not give `want` bytes
static bool unpack(const std::vector<unsigned char> &in, std::vector<unsigned char> &out, size_t want) {
    size_t at = 2, bits = 0;
    unsigned held = 0;
    bool bad = in.size() < 6 || (in[0] & 15) != 8 || (in[0] * 256u + in[1]) % 31 != 0 || (in[1] & 32);
    const auto take = [&](unsigned n) {
        while (bits < n) { if (at >= in.size()) { bad = true; return 0u; } held |= static_cast<unsigned>(in[at++]) << bits, bits += 8; }
        const unsigned v = held & ((1u << n) - 1);
        held >>= n, bits -= n;
        return v;
    };
    struct Code { unsigned short count[16] = {}, symbol[288] = {}; };
    const auto build = [](Code &c, const unsigned char *length, int n) {
        std::memset(c.count, 0, sizeof c.count);
        for (int i = 0; i < n; ++i) ++c.count[length[i]];
        c.count[0] = 0;
        unsigned short from[16] = {};
        for (int i = 1; i < 15; ++i) from[i + 1] = static_cast<unsigned short>(from[i] + c.count[i]);
        for (int i = 0; i < n; ++i) if (length[i]) c.symbol[from[length[i]]++] = static_cast<unsigned short>(i);
    };
    const auto next = [&](const Code &c) {
        int code = 0, first = 0, index = 0;
        for (int n = 1; n < 16 && !bad; ++n) {
            code |= static_cast<int>(take(1));
            if (code - c.count[n] < first) return static_cast<int>(c.symbol[index + code - first]);
            index += c.count[n], first = (first + c.count[n]) << 1, code <<= 1;
        }
        bad = true;
        return 0;
    };
    static const unsigned short kLen[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258}, kDist[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const unsigned char kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const size_t begin = out.size();
    for (bool last = false; !last && !bad;) {
        last = take(1);
        const unsigned kind = take(2);
        if (kind == 0) {
            held = 0, bits = 0;
            if (at + 4 > in.size()) return false;
            const size_t n = in[at] | in[at + 1] << 8;
            at += 4;
            if (at + n > in.size() || out.size() - begin + n > want) return false;
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(at), in.begin() + static_cast<std::ptrdiff_t>(at + n)), at += n;
            continue;
        }
        if (kind == 3) return false;
        Code letters, distances;
        unsigned char length[320] = {};
        if (kind == 1) {
            for (int i = 0; i < 288; ++i) length[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            build(letters, length, 288);
            for (int i = 0; i < 30; ++i) length[i] = 5;
            build(distances, length, 30);
        } else {
            const int nl = static_cast<int>(take(5)) + 257, nd = static_cast<int>(take(5)) + 1, nc = static_cast<int>(take(4)) + 4;
            if (nl > 286 || nd > 30) return false;
            for (int i = 0; i < nc; ++i) length[kOrder[i]] = static_cast<unsigned char>(take(3));
            Code c;
            build(c, length, 19), std::memset(length, 0, sizeof length);
            for (int i = 0; i < nl + nd && !bad;) {
                const int s = next(c);
                if (s < 16) { length[i++] = static_cast<unsigned char>(s); continue; }
                const unsigned char v = s == 16 && i ? length[i - 1] : 0;
                for (int n = s == 16 ? 3 + static_cast<int>(take(2)) : s == 17 ? 3 + static_cast<int>(take(3)) : 11 + static_cast<int>(take(7)); n--;) { if (i >= nl + nd) return false; length[i++] = v; }
            }
            build(letters, length, nl), build(distances, length + nl, nd);
        }
        while (!bad) {
            const int s = next(letters);
            if (s == 256) break;
            if (s < 256) { if (out.size() - begin >= want) return false; out.push_back(static_cast<unsigned char>(s)); continue; }
            if (s > 285) return false;
            const unsigned k = static_cast<unsigned>(s - 257), n = kLen[k] + take(k < 8 || k == 28 ? 0 : (k - 4) / 4), e = static_cast<unsigned>(next(distances));
            if (e > 29) return false;
            const size_t d = kDist[e] + take(e < 4 ? 0 : (e - 2) / 2);
            if (d > out.size() - begin || out.size() - begin + n > want) return false;
            for (unsigned i = 0; i < n; ++i) out.push_back(out[out.size() - d]);
        }
    }
    return !bad && out.size() - begin == want;
}
static bool file_in(const std::wstring &archive, const char *wanted, std::vector<unsigned char> &out) {
    const HANDLE f = CreateFileW(archive.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{f};
    unsigned char head[16];
    if (!read_at(f, 0, head, 16) || std::memcmp(head, "SRYK", 4)) return false;
    const unsigned whole = le32(head + 4), n = le32(head + 8);
    if (n > 100000 || whole > (16u << 20) || whole < 16 + n * 48 + 4) return false;
    std::vector<unsigned char> h(whole);
    if (!read_at(f, 0, h.data(), whole)) return false;
    const auto u64 = [&](size_t at) { return le32(&h[at]) | static_cast<unsigned long long>(le32(&h[at + 4])) << 32; };
    const size_t list = 16 + n * size_t{16}, names = list + n * size_t{32} + 4, blocks = names - 4 + le32(&h[names - 4]);
    for (size_t i = 0; i < n && blocks < whole; ++i) {
        const size_t e = list + i * 32, name = names + static_cast<size_t>(u64(e + 24));
        if (name >= blocks) continue;
        const std::string is(reinterpret_cast<const char *>(&h[name]), strnlen(reinterpret_cast<const char *>(&h[name]), blocks - name));
        if (is.find(wanted) == std::string::npos) continue;
        const unsigned long long bytes = u64(e + 8);
        unsigned long long at = u64(e + 16);
        if (bytes > (8u << 20)) return false;
        for (size_t b = le32(&h[e]), left = static_cast<size_t>(bytes); left; ++b) {
            if (blocks + b * 2 + 2 > whole) return false;
            const size_t raw = std::min<size_t>(65536, left), packed = h[blocks + b * 2] | h[blocks + b * 2 + 1] << 8;
            std::vector<unsigned char> in(packed ? packed : raw);
            if (!read_at(f, at, in.data(), static_cast<DWORD>(in.size()))) return false;
            if (packed && packed != raw) { if (!unpack(in, out, raw)) return false; }
            else out.insert(out.end(), in.begin(), in.end());
            at += in.size(), left -= raw;
        }
        return true;
    }
    return false;
}
static std::wstring from_registry(HKEY root, const wchar_t *key, const wchar_t *name) {
    wchar_t v[1024];
    DWORD bytes = sizeof v;
    return RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, v, &bytes) == ERROR_SUCCESS ? std::wstring(v) : std::wstring();
}
static std::vector<std::string> said_by(const std::string &text, const char *key) {   // the values of a key in one of Steam's own files: "key"  "value"
    std::vector<std::string> r;
    const std::string k = std::string("\"") + key + "\"";
    for (size_t at = 0; (at = text.find(k, at)) != std::string::npos; at += k.size()) {
        const size_t a = text.find('"', at + k.size()), b = a == std::string::npos ? a : text.find('"', a + 1);
        if (b == std::string::npos) break;
        std::string v;
        for (size_t i = a + 1; i < b; ++i) if (text[i] != '\\' || text[i - 1] != '\\' || v.empty() || v.back() != '\\') v += text[i];
        r.push_back(v);
    }
    return r;
}
static std::wstring hd_remaster() {   // its folder; empty: it is not on this PC. FFX_HD_REMASTER=<folder> (tests), "none": as if it were not
    wchar_t t[MAX_PATH];
    if (GetEnvironmentVariableW(L"FFX_HD_REMASTER", t, MAX_PATH)) return std::wcscmp(t, L"none") ? t : L"";
    std::wstring steam = from_registry(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (steam.empty()) steam = from_registry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath");
    if (steam.empty()) return {};
    std::vector<std::wstring> libraries{steam};
    for (const std::string &p : said_by(read_text(steam + L"\\steamapps\\libraryfolders.vdf"), "path")) libraries.push_back(from_utf8(p));
    for (const std::wstring &l : libraries)
        for (const std::string &d : said_by(read_text(l + L"\\steamapps\\appmanifest_359870.acf"), "installdir"))
            if (const std::wstring dir = l + L"\\steamapps\\common\\" + from_utf8(d); exists(dir + L"\\data\\metamenu.vbf")) return dir;
    return {};
}
static sound::Clip sound_of_play() {   // empty: it is not there
    std::vector<unsigned char> b;
    const std::wstring dir = hd_remaster();
    if (dir.empty() || !file_in(dir + L"\\data\\metamenu.vbf", "metamenu_sfx_comfirme.vag", b) || b.size() < 64 || std::memcmp(b.data(), "VAGp", 4)) return {};
    stage::Sample s;
    s.blocks.assign(b.begin() + 48, b.begin() + 48 + static_cast<std::ptrdiff_t>((b.size() - 48) / 16 * 16));
    return sound::decode(s);
}
}  // namespace start_sound
