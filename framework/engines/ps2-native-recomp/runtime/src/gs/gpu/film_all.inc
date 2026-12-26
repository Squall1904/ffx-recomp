// ---- All the films at once (part of film.inc): PS2_HD_FILMS_ALL=<disc image>, the launcher's "All the HD films at once" ----
// No game runs: the films are read from the disc (ipu/film_reader.cpp), go through the same work as when they play, and are written to PS2_HD_FILMS_DIR as the shelf above wants them, a
// part of 30 seconds at a time; the program ends then. What is there already stays, so a run that was stopped goes on with the next part.
// PS2_HD_FILMS_PROGRESS=<file>: "done all film films files bytes[ end]" for whoever waits (the first two in pictures). Ends with 0; 3: the disc could not be read, or has no films;
// 4: less than 2 GB free on the disk; 6: this card cannot run the network; 8: this Windows cannot write films.
namespace all {
constexpr std::uint32_t kWarm = 24;       // pictures made before a part that does not begin with the film's first: what the ones before have shown
struct Fed { std::size_t film = 0; std::uint32_t number = 0; bool begins = false, keep = false; std::uint32_t w = 0, h = 0; std::vector<std::uint32_t> words; std::vector<std::uint8_t> green; };
struct Out { std::size_t film = 0; std::uint32_t number = 0; std::uint64_t mark = 0; std::vector<std::uint8_t> nv12; };
template <typename T> struct Line {       // between two of the threads
    std::mutex lock;
    std::condition_variable wake;
    std::deque<T> all;
    std::size_t most;
    bool closed = false;
    explicit Line(std::size_t n) : most(n) {}
    bool put(T &&v) {
        std::unique_lock<std::mutex> hold(lock);
        wake.wait(hold, [&] { return closed || all.size() < most; });
        if (closed) return false;
        all.push_back(std::move(v)), wake.notify_all();
        return true;
    }
    // 1: here is one; 0: not yet; -1: there will be none
    int get(T &v, bool wait) {
        std::unique_lock<std::mutex> hold(lock);
        if (wait) wake.wait(hold, [&] { return closed || !all.empty(); });
        if (all.empty()) return closed ? -1 : 0;
        v = std::move(all.front()), all.pop_front(), wake.notify_all();
        return 1;
    }
    void close(bool drop = false) { std::lock_guard<std::mutex> hold(lock); closed = true; if (drop) all.clear(); wake.notify_all(); }
};
double apart(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b, std::size_t bright) {   // how far two pictures are from each other (their brightness)
    double e = 0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < bright; i += 7, ++n) { const double d = static_cast<double>(a[i]) - b[i]; e += d * d; }
    return n ? std::sqrt(e / static_cast<double>(n)) : 0;
}
// Whether this Windows writes films that it can read again: with the graphics card's encoder, or else its own. A second of a picture that moves
bool try_out(bool &hardware, std::uint32_t kbits) {
    const std::uint32_t pw = 640 * kept::kTimes, ph = 416 * kept::kTimes;
    std::vector<std::vector<std::uint8_t>> p(4, std::vector<std::uint8_t>(static_cast<std::size_t>(pw) * ph * 3 / 2));
    for (std::uint32_t k = 0; k < p.size(); ++k) {
        for (std::uint32_t y = 0; y < ph; ++y) for (std::uint32_t x = 0; x < pw; ++x) p[k][static_cast<std::size_t>(y) * pw + x] = static_cast<std::uint8_t>(40 + (((x + k * 8) / 64 + y / 64) % 6) * 28 + ((x + k * 8) % 64) / 4);
        for (std::uint32_t y = 0; y < ph / 2; ++y) for (std::uint32_t x = 0; x < pw; ++x) p[k][static_cast<std::size_t>(ph + y) * pw + x] = static_cast<std::uint8_t>(x & 1 ? 90 + y / 16 : 160 - x / 40);
    }
    for (const bool hard : {true, false}) {
        const std::string path = kept::stem(0, 0) + ".part.mp4";
        std::string why;
        bool ok = false;
        double off = 0;
        if (auto out = filmfile::write(path, pw, ph, kbits, hard, why)) {
            ok = true;
            for (int i = 0; i < 24 && ok; ++i) ok = out->add(p[static_cast<std::size_t>(i % 4)].data());
            ok = out->close() && ok;
            out.reset();
            auto in = ok ? filmfile::read(path, pw, ph) : nullptr;
            std::vector<std::uint8_t> got;
            std::uint32_t at = 0, n = 0;
            for (; in && in->next(got, at); ++n) off = std::max(off, at == n ? apart(got, p[n % 4], static_cast<std::size_t>(pw) * ph) : 99.0);
            ok = n == 24 && off < 10;
            in.reset();
        }
        std::error_code ec;
        std::filesystem::remove(os::path(path), ec);
        std::fprintf(stderr, "[gpu] all the films: %s encoder: %s (off by %.1f)%s%s\n", hard ? "the graphics card's" : "Windows' own", ok ? "good" : "cannot be used", off, why.empty() ? "" : ", ", why.c_str());
        if (ok) return hardware = hard, true;
    }
    return false;
}

void make(const std::string &iso) {
    using C = std::chrono::steady_clock;
    const auto t0 = C::now();
    const auto end = [&](int code, const char *why) { std::fprintf(stderr, "[gpu] all the films: %s, after %.1f s\n", why, std::chrono::duration<double>(C::now() - t0).count()); std::fflush(nullptr); std::_Exit(code); };
    const std::string progress = os::env("PS2_HD_FILMS_PROGRESS"), folder = os::env("PS2_HD_FILMS_DIR");
    std::atomic<std::uint64_t> done{0}, bytes{0};
    std::atomic<std::size_t> at_film{0}, files{0};
    std::uint64_t total = 0;
    std::vector<ps2::ipu::FilmAt> films;
    const auto tell = [&](bool last) {
        static C::time_point then{};
        if (progress.empty() || (!last && C::now() - then < std::chrono::milliseconds(200))) return;
        then = C::now();
        if (std::ofstream f(os::path(progress), std::ios::trunc); f) f << done.load() << " " << total << " " << at_film.load() + 1 << " " << films.size() << " " << files.load() << " " << bytes.load() << (last ? " end\n" : "\n");
    };
    if (folder.empty() || !filmfile::ready()) end(8, "this Windows cannot write films (it has no Media Foundation)");
    if (times != 4 || !net_ready() || !programs()) end(6, "this card cannot run the network");
    filmfile::stay_awake();
    std::error_code ec;
    std::filesystem::create_directories(os::path(folder), ec);
    for (std::filesystem::directory_iterator it(os::path(folder), ec), stop; !ec && it != stop; it.increment(ec))
        if (os::utf8(it->path().filename()).find(".part.") != std::string::npos) { std::error_code e; std::filesystem::remove(it->path(), e); }   // (of a run that was stopped)
    const std::uint32_t kbits = os::env("PS2_HD_FILMS_KBITS").empty() ? 20000u : static_cast<std::uint32_t>(std::atoi(os::env("PS2_HD_FILMS_KBITS").c_str()));
    bool hardware = true;
    if (!try_out(hardware, kbits)) end(8, "this Windows cannot write films");
    // The films on the disc
    std::FILE *disc = os::open(iso, "rb");
    std::uint64_t size = 0;
#ifdef _WIN32
    if (disc && _fseeki64(disc, 0, SEEK_END) == 0) size = static_cast<std::uint64_t>(std::max<long long>(0, _ftelli64(disc)));
#else
    if (disc && fseeko(disc, 0, SEEK_END) == 0) size = static_cast<std::uint64_t>(std::max<long long>(0, static_cast<long long>(ftello(disc))));
#endif
    const ps2::ipu::ReadSectors sectors = [&](std::uint32_t from, std::uint32_t count, void *to) {
        const std::uint64_t where_ = static_cast<std::uint64_t>(from) * 2048, much = static_cast<std::uint64_t>(count) * 2048;
        if (where_ + much > size) return false;
#ifdef _WIN32
        if (_fseeki64(disc, static_cast<long long>(where_), SEEK_SET) != 0) return false;
#else
        if (fseeko(disc, static_cast<off_t>(where_), SEEK_SET) != 0) return false;
#endif
        return std::fread(to, 1, much, disc) == much;
    };
    if (size) films = ps2::ipu::find_films(sectors, static_cast<std::uint32_t>(size / 2048), nullptr);
    if (films.empty()) end(3, "no films in the disc image");
    std::vector<std::uint64_t> names;
    std::vector<std::vector<bool>> there;     // by film and part
    for (std::size_t i = 0; i < films.size(); ++i) {
        const std::uint64_t name = ps2::ipu::film_name(films[i].sizes.data(), films[i].sizes.size());
        if (std::find(names.begin(), names.end(), name) != names.end()) { films.erase(films.begin() + static_cast<std::ptrdiff_t>(i)), --i; continue; }   // (the same one twice)
        // (What is kept is all of one size: the four films of another width are made while they play.)
        std::vector<std::uint32_t> first;
        std::uint32_t fw = 640, fh = 416;
        if (ps2::ipu::FilmReader one(sectors, films[i]); one.next(first, fw, fh) && (fw != 640 || fh != 416)) { films.erase(films.begin() + static_cast<std::ptrdiff_t>(i)), --i; continue; }
        names.push_back(name), total += films[i].sizes.size();
        const std::uint32_t count = static_cast<std::uint32_t>(films[i].sizes.size());
        std::vector<bool> have;
        for (std::uint32_t k = 0; k * kept::kPart < count; ++k) {
            std::uint32_t in_all = 0;
            std::vector<std::uint64_t> m;
            have.push_back(kept::marks(name, k, 640, 416, in_all, m) && in_all == count);
            if (have.back()) done += std::min(kept::kPart, count - k * kept::kPart), files += 1;
        }
        there.push_back(have);
    }
    std::fprintf(stderr, "[gpu] all the films: %zu on the disc, %llu pictures, %llu of them made already; %u kbit/s\n", films.size(), static_cast<unsigned long long>(total), static_cast<unsigned long long>(done.load()), kbits);
    if (const std::string only = os::env("PS2_HD_FILMS_ONLY"); !only.empty()) {   // (tests: some films, by name or by the sector they begin on, with commas)
        const std::string list = "," + only + ",";
        for (std::size_t i = 0; i < films.size(); ++i) {
            char t[40];
            std::snprintf(t, sizeof t, ",%016llx,", static_cast<unsigned long long>(names[i]));
            if (list.find(t) == std::string::npos && list.find("," + std::to_string(films[i].sector) + ",") == std::string::npos) there[i].assign(there[i].size(), true);
        }
    }
    if (tells()) for (std::size_t i = 0; i < films.size(); ++i) std::fprintf(stderr, "[film] %zu: sector %u, %zu pictures, %016llx\n", i, films[i].sector, films[i].sizes.size(), static_cast<unsigned long long>(names[i]));
    tell(false);
    std::atomic<bool> unread{false}, full{false}, unwritten{false};
    Line<Fed> fed(6);
    Line<Out> out(5);
    std::mutex spare_lock;
    std::vector<std::vector<std::uint8_t>> spare;
    // The disc's pictures
    std::thread reader([&] {
        for (std::size_t i = 0; i < films.size(); ++i) {
            ps2::ipu::FilmReader film(sectors, films[i]);
            const std::uint32_t count = static_cast<std::uint32_t>(films[i].sizes.size());
            for (std::uint32_t k = 0; k < there[i].size(); ++k) {
                if (there[i][k]) continue;
                std::uint32_t last = k;
                while (last + 1 < there[i].size() && !there[i][last + 1]) ++last;
                const std::uint32_t first = k * kept::kPart, warm = first - std::min(first, kWarm), stop = std::min(count, (last + 1) * kept::kPart);
                bool ok = film.seek(warm);
                for (std::uint32_t n = warm; n < stop; ++n) {
                    Fed f;
                    f.film = i, f.number = n, f.begins = n == warm, f.keep = n >= first;
                    ok = ok && film.next(f.words, f.w, f.h);
                    if (!ok) { std::fprintf(stderr, "[gpu] all the films: film %zu cannot be read at picture %u\n", i, n), unread = true; break; }
                    f.green.resize(f.words.size());
                    for (std::size_t p = 0; p < f.words.size(); ++p) f.green[p] = static_cast<std::uint8_t>(f.words[p] >> 8);
                    if (!fed.put(std::move(f))) return;
                }
                k = last;
            }
        }
        fed.close();
    });
    // The files
    std::thread writer([&] {
        const std::uint32_t pw = 640 * kept::kTimes, ph = 416 * kept::kTimes;
        std::unique_ptr<filmfile::Writer> file;
        std::string name;
        std::vector<std::uint64_t> marks;
        std::vector<std::uint8_t> proof;       // one of the part's pictures, held against the file
        std::uint32_t proof_at = 0;
        const auto fail = [&](const char *what) { std::fprintf(stderr, "[gpu] all the films: %s: %s\n", name.c_str(), what), unwritten = true, file.reset(), out.close(true), fed.close(true); };
        for (Out o; out.get(o, true) > 0;) {
            const std::uint32_t part = o.number / kept::kPart, at = o.number % kept::kPart, count = static_cast<std::uint32_t>(films[o.film].sizes.size()), in_part = std::min(kept::kPart, count - part * kept::kPart);
            if (!at) {
                std::string why;
                std::error_code e;
                const auto room_ = std::filesystem::space(os::path(folder), e);
                name = kept::stem(names[o.film], part), marks.clear(), proof_at = in_part / 2;
                if (!e && room_.available < (2ull << 30)) { full = true, out.close(true), fed.close(true); return; }
                file = filmfile::write(name + ".part.mp4", pw, ph, kbits, hardware, why);
                if (!file) return fail(why.c_str());
            }
            if (!file || marks.size() != at) return fail("a picture is missing");
            if (!file->add(o.nv12.data())) return fail("a picture was not taken");
            marks.push_back(o.mark);
            if (at == proof_at) proof = o.nv12;
            { std::lock_guard<std::mutex> hold(spare_lock); if (spare.size() < 8) spare.push_back(std::move(o.nv12)); }
            done += 1;
            if (at + 1 < in_part) continue;
            const bool closed = file->close();
            file.reset();
            if (!closed) return fail("the file was not finished");
            {
                auto in = filmfile::read(name + ".part.mp4", pw, ph);
                std::vector<std::uint8_t> got;
                std::uint32_t n = 0;
                const bool same = in && in->seek(proof_at) && in->next(got, n) && n == proof_at;
                const double off = same ? apart(got, proof, static_cast<std::size_t>(pw) * ph) : 99;
                if (off > 16) return fail(same ? "the file does not show what was written" : "the file cannot be read again");
            }
            std::error_code e;
            std::filesystem::rename(os::path(name + ".part.mp4"), os::path(name + ".mp4"), e);
            if (e) return fail("the file cannot be put in its place");
            {
                std::ofstream f(os::path(name + ".part.txt"), std::ios::trunc | std::ios::binary);
                f << "1 640 416 " << part * kept::kPart << ' ' << in_part << ' ' << count << '\n' << std::hex;
                for (const std::uint64_t m : marks) f << m << '\n';
                if (!f.flush()) return fail("its list cannot be written");
            }
            std::filesystem::rename(os::path(name + ".part.txt"), os::path(name + ".txt"), e);
            if (e) return fail("its list cannot be put in its place");
            const std::uint64_t much = std::filesystem::file_size(os::path(name + ".mp4"), e);
            files += 1, bytes += e ? 0 : much;
            if (part == 0 || part * kept::kPart + in_part == count) std::fprintf(stderr, "[gpu] all the films: film %zu, part %u: %u pictures, %.1f MB\n", o.film, part, in_part, static_cast<double>(much) / 1e6);
        }
    });
    // The card
    struct Back { WGPUBuffer read = nullptr; std::atomic<int> state{0}; Out what; };   // 0 free, 1 on its way, 2 here, 3 lost
    std::array<Back, 4> back;
    std::size_t first = 0, on_way = 0;
    std::uint64_t large = 0;
    const auto breathe = [&] { wgpuDevicePoll(g_device, false, nullptr), wgpuInstanceProcessEvents(g_instance); };
    const auto hand_on = [&](bool wait) {   // the oldest picture that is on its way back
        if (!on_way) return;
        Back &b = back[first];
        while (wait && b.state.load() == 1) { breathe(); if (b.state.load() == 1) std::this_thread::sleep_for(std::chrono::microseconds(300)); }
        if (b.state.load() < 2) return;
        if (b.state.load() == 2) {
            const auto *p = static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(b.read, 0, large));
            { std::lock_guard<std::mutex> hold(spare_lock); if (!spare.empty()) b.what.nv12 = std::move(spare.back()), spare.pop_back(); }
            b.what.nv12.resize(large);
            if (p) std::memcpy(b.what.nv12.data(), p, large);
            wgpuBufferUnmap(b.read);
            out.put(std::move(b.what));
        } else unwritten = true;
        b.state = 0, first = (first + 1) % back.size(), --on_way;
    };
    const double each = net_ms > 0 ? net_ms + kFollowMs : 60;
    const int some = std::max(1, static_cast<int>(pieces() * std::min(1.0, 35.0 / each)));   // (never long without letting the PC's own picture through)
    double clock = 0;
    Fed f;
    for (;;) {
        const int got = fed.get(f, on_way == 0);
        if (got < 0) break;
        if (!got) { hand_on(true); continue; }
        if (f.begins) forget(), clock += 1000;
        if (!room(f.w, f.h) || !kept::colours.room(w * times, h * times, shown)) end(6, "no room on the card");
        // it comes as the game's do
        Sent &s = sent[0];
        s.dbp = 0, s.dbw = 10, s.rows = 32, s.used = ++sent_uses;
        if (s.green.size() != kSentW * kSentH) s.green.assign(kSentW * kSentH, 0);
        for (std::uint32_t y = 0; y < h; ++y) std::memcpy(s.green.data() + static_cast<std::size_t>(y) * kSentW, f.green.data() + static_cast<std::size_t>(y) * w, w);
        DisplaySource src{};
        src.fbw = 10, src.width = w, src.height = h;
        told_five = static_cast<int>(f.number % 5);   // (a film begins with the first of a five; some leave it on the way, which is seen as in the game: Five)
        Pic &n = arrived(src, clock += 2);
        n.taken = true;
        wgpuQueueWriteBuffer(g_queue, pics, static_cast<std::uint64_t>(where(&n)) * 4, f.words.data(), f.words.size() * 4);
        due = last_frame, on_screen = 0;
        if (!start()) end(6, "the work on a picture does not begin");
        const int slot = job.slot;
        for (bool whole = false; !whole;) {
            int left = some;
            WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
            whole = work(enc, left);
            if (!whole && !job.on) end(6, "the network does not run on this card");
            Back *b = nullptr;
            if (whole && f.keep) {
                kept::colours.run(enc, false, w * times, h * times, place(slot));
                while (on_way == back.size()) hand_on(true);
                b = &back[(first + on_way) % back.size()];
                if (large != kept::colours.bytes) { large = kept::colours.bytes; for (Back &q : back) if (q.read) wgpuBufferRelease(q.read), q.read = nullptr; }
                if (!b->read && !(b->read = make_buffer(large, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst))) end(6, "no room to read the pictures back");
                wgpuCommandEncoderCopyBufferToBuffer(enc, kept::colours.nv, 0, b->read, 0, large);
            }
            WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
            wgpuQueueSubmit(g_queue, 1, &cmd);
            wgpuCommandBufferRelease(cmd), wgpuCommandEncoderRelease(enc);
            if (b) {
                b->state = 1, b->what = Out{}, b->what.film = f.film, b->what.number = f.number, b->what.mark = kept::mark_of(f.green), ++on_way;
                WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
                cb.mode = WGPUCallbackMode_AllowProcessEvents, cb.userdata1 = b;
                cb.callback = [](WGPUMapAsyncStatus st, WGPUStringView, void *data, void *) { static_cast<Back *>(data)->state = st == WGPUMapAsyncStatus_Success ? 2 : 3; };
                wgpuBufferMapAsync(b->read, WGPUMapMode_Read, 0, large, cb);
            }
            if (!whole || !f.keep) wgpuDevicePoll(g_device, true, nullptr);
        }
        breathe();
        hand_on(on_way >= 3);
        at_film = f.film, tell(false);
        if (unwritten.load() || full.load()) break;
    }
    while (on_way && !unwritten.load() && !full.load()) hand_on(true);
    out.close(), fed.close(true);
    writer.join(), reader.join();
    tell(true);
    std::fprintf(stderr, "[gpu] all the films: %zu files, %.0f MB written, %llu of %llu pictures\n", files.load(), static_cast<double>(bytes.load()) / 1e6, static_cast<unsigned long long>(done.load()), static_cast<unsigned long long>(total));
    if (full.load()) end(4, "stopped: less than 2 GB free on the disk");
    if (unwritten.load()) end(8, "stopped: a file could not be written");
    end(unread.load() ? 3 : 0, unread.load() ? "a part of the disc could not be read" : "done");
}
}
