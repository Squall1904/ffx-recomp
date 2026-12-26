// ---- The films made HD beforehand (part of film.inc) ----
// film_all.inc makes them (the launcher's "All the HD films at once") and keeps them on the disk, in PS2_HD_FILMS_DIR: 30 seconds a file, by the film (a number made from the sizes of its
// pictures, which its header on the disc says) and the part of it, an .mp4 and beside it a .txt with a number for each of its pictures, made from the green of the disc's own. So every
// picture the game shows is known by itself, also after a state was loaded in the middle of a film. A thread reads them ahead of the game.
namespace kept {
const std::uint32_t kPart = [] { const int n = std::atoi(os::env("PS2_HD_FILMS_PART").c_str()); return n > 0 ? static_cast<std::uint32_t>(n) : 750u; }();   // pictures a file (tests: fewer)
constexpr std::uint32_t kAhead = 6, kTimes = 4;   // pictures read ahead; as many times as wide and high as the disc's
std::string stem(std::uint64_t film, std::uint32_t part) {
    static const std::string dir = os::env("PS2_HD_FILMS_DIR");
    char t[40];
    std::snprintf(t, sizeof t, "%016llx-%03u", static_cast<unsigned long long>(film), part);
    return dir + "/" + t;
}
std::uint64_t mark_of(const std::vector<std::uint8_t> &green) { return XXH3_64bits(green.data(), green.size()); }
// The numbers of a part's pictures; false: it is not there
bool marks(std::uint64_t film, std::uint32_t part, std::uint32_t w, std::uint32_t h, std::uint32_t &all, std::vector<std::uint64_t> &to) {
    const std::string name = stem(film, part);
    std::error_code ec;
    std::ifstream f(os::path(name + ".txt"));
    std::uint32_t version = 0, tw = 0, th = 0, first = 0, count = 0;
    if (!f || !(f >> version >> tw >> th >> first >> count >> all) || version != 1 || tw != w || th != h || first != part * kPart || !count || count > kPart || first + count > all) return false;
    to.resize(std::max<std::size_t>(to.size(), first + count), 0);
    f >> std::hex;
    for (std::uint32_t i = 0; i < count; ++i) if (!(f >> to[first + i])) return false;
    return std::filesystem::exists(os::path(name + ".mp4"), ec);
}

struct Shelf {
    std::mutex lock;
    std::condition_variable wake;
    std::uint64_t film = 0;                       // the film asked for (0: none)
    std::uint32_t turn = 0;                       // one more with every film
    enum { nothing, looking, there, missing } state = nothing;
    std::vector<std::uint64_t> marks;             // by picture
    std::vector<std::pair<std::uint64_t, int>> by_mark;   // in order
    int last = -1;                                // the picture the game showed last
    int next = 0, seek = -1;                      // what the thread reads next; where it is to go
    std::deque<std::pair<int, std::vector<std::uint8_t>>> have;
    std::vector<std::vector<std::uint8_t>> spare;
    std::uint64_t late = 0;
};
Shelf &shelf = *new Shelf;                        // (the thread may still use it when the program ends)
std::uint64_t asked = 0;                          // (the drawing thread's) the film the shelf was told of

void thread() {
#ifdef _WIN32
    lower_this_thread();
#endif
    Shelf &s = shelf;
    std::unique_ptr<filmfile::Reader> reader;
    std::uint32_t turn = 0, part = 0;
    std::unique_lock<std::mutex> hold(s.lock);
    for (;;) {
        s.wake.wait(hold, [&] { return s.turn != turn || (s.state == Shelf::there && (s.seek >= 0 || (s.have.size() < kAhead && s.next < static_cast<int>(s.marks.size())))); });
        if (s.turn != turn) {   // another film: what there is of it
            turn = s.turn;
            const std::uint64_t film = s.film;
            hold.unlock();
            reader.reset();
            std::vector<std::uint64_t> all;
            std::uint32_t count = 0, k = 0;
            bool whole = film && marks(film, 0, 640, 416, count, all);
            for (k = 1; whole && k * kPart < count; ++k) whole = marks(film, k, 640, 416, count, all);
            std::vector<std::pair<std::uint64_t, int>> by;
            if (whole) for (std::size_t i = 0; i < all.size(); ++i) by.emplace_back(all[i], static_cast<int>(i));
            std::sort(by.begin(), by.end());
            hold.lock();
            if (s.turn != turn) continue;
            s.marks.swap(all), s.by_mark.swap(by), s.next = 0, s.seek = -1, s.last = -1;
            s.state = whole ? Shelf::there : Shelf::missing;
            continue;
        }
        bool go = false;
        if (s.seek >= 0) {
            for (auto &p : s.have) s.spare.push_back(std::move(p.second));
            s.have.clear(), s.next = s.seek, s.seek = -1, go = true;
        }
        const int number = s.next;
        const std::uint64_t film = s.film;
        std::vector<std::uint8_t> bytes;
        if (!s.spare.empty()) bytes = std::move(s.spare.back()), s.spare.pop_back();
        hold.unlock();
        const std::uint32_t in = static_cast<std::uint32_t>(number) / kPart, at = static_cast<std::uint32_t>(number) % kPart;
        if (!reader || in != part) {
            reader = filmfile::read(stem(film, in) + ".mp4", 640 * kTimes, 416 * kTimes), part = in, go = at != 0;
        }
        std::uint32_t got = 0;
        bool ok = reader && (!go || reader->seek(at));
        do ok = ok && reader->next(bytes, got); while (ok && got < at);
        ok = ok && got == at;
        hold.lock();
        if (s.turn != turn) { s.spare.push_back(std::move(bytes)); continue; }
        if (!ok) {   // (a file that cannot be read: this film goes on as if there were none)
            std::fprintf(stderr, "[gpu] films: %s.mp4 cannot be read at picture %u\n", stem(film, in).c_str(), at);
            s.state = Shelf::missing, reader.reset();
            continue;
        }
        if (s.seek >= 0) { s.spare.push_back(std::move(bytes)); continue; }
        s.have.emplace_back(number, std::move(bytes)), s.next = number + 1;
    }
}
bool on() {
    static const bool can = !os::env("PS2_HD_FILMS_DIR").empty() && filmfile::ready();
    return can;
}
// The film that plays, as the disc's side knows it: tells the thread when it is another one
void look() {
    const std::uint64_t film = ps2::iop::kernel::film_name();
    if (film == asked || !on()) return;
    asked = film;
    static bool started = false;
    if (!started) started = true, std::thread(thread).detach();
    { std::lock_guard<std::mutex> hold(shelf.lock); shelf.film = film, ++shelf.turn, shelf.state = Shelf::looking; }
    shelf.wake.notify_one();
}
bool looking() { std::lock_guard<std::mutex> hold(shelf.lock); return shelf.state == Shelf::looking; }
bool there() { std::lock_guard<std::mutex> hold(shelf.lock); return shelf.state == Shelf::there; }
// Which picture of the film this is; -1: none that is known
int number(const std::vector<std::uint8_t> &green) {
    if (green.empty()) return -1;
    const std::uint64_t m = mark_of(green);
    std::lock_guard<std::mutex> hold(shelf.lock);
    Shelf &s = shelf;
    if (s.state != Shelf::there) return -1;
    for (int k = s.last + 1; k < std::min(s.last + 5, static_cast<int>(s.marks.size())); ++k) if (s.marks[static_cast<std::size_t>(k)] == m) return s.last = k;
    int best = -1;   // (somewhere else: the one nearest to the last one)
    for (auto it = std::lower_bound(s.by_mark.begin(), s.by_mark.end(), std::make_pair(m, -1)); it != s.by_mark.end() && it->first == m; ++it)
        if (best < 0 || std::abs(it->second - s.last) < std::abs(best - s.last)) best = it->second;
    if (best >= 0) s.last = best;
    return best;
}
// Picture `n` of the film: 1: here it is; 0: it is on its way; -1: there is none
int take(int n, std::vector<std::uint8_t> &to) {
    std::lock_guard<std::mutex> hold(shelf.lock);
    Shelf &s = shelf;
    if (n < 0 || s.state != Shelf::there) return -1;
    while (!s.have.empty() && s.have.front().first < n) s.spare.push_back(std::move(s.have.front().second)), s.have.pop_front();
    int got = 0;
    if (!s.have.empty() && s.have.front().first == n) {
        if (!to.empty()) s.spare.push_back(std::move(to));
        to = std::move(s.have.front().second), s.have.pop_front(), got = 1;
    } else if (s.seek < 0 && (!s.have.empty() || s.next > n || s.next + 12 < n)) {
        s.seek = n;   // (another place in the film: a state was loaded)
    }
    shelf.wake.notify_one();
    return got;
}

// Pictures as the files have them (NV12: a brightness for each pixel, a colour for each two by two, in the ranges of television) and as the card shows them
struct Colours {
    WGPUBuffer nv = nullptr, words = nullptr, of = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBindGroup group = nullptr;
    WGPUComputePipeline pack = nullptr, unpack = nullptr;
    std::uint64_t bytes = 0;
    static const char *text() {
        return R"wgsl(
struct C { w: u32, h: u32, at: u32, x: u32 }
@group(0) @binding(0) var<storage, read_write> picture: array<u32>;
@group(0) @binding(1) var<storage, read_write> nv: array<u32>;
@group(0) @binding(2) var<uniform> c: C;
fn rgb(v: u32) -> vec3<f32> { return vec3<f32>(f32(v & 255u), f32((v >> 8u) & 255u), f32((v >> 16u) & 255u)); }
@compute @workgroup_size(8, 8)
fn pack(@builtin(global_invocation_id) g: vec3<u32>) {   // 4 x 2 pixels
    let x = g.x * 4u; let y = g.y * 2u; let row = c.w / 4u;
    if (x >= c.w || y >= c.h) { return; }
    var luma: array<u32, 2>; var blue: array<f32, 2>; var red: array<f32, 2>;
    for (var j = 0u; j < 2u; j = j + 1u) { for (var i = 0u; i < 4u; i = i + 1u) {
        let p = rgb(picture[c.at + (y + j) * c.w + x + i]); let l = dot(p, vec3<f32>(0.2126, 0.7152, 0.0722));
        luma[j] = luma[j] | (u32(clamp(l * (219.0 / 255.0) + 16.5, 16.0, 235.0)) << (i * 8u));
        blue[i / 2u] = blue[i / 2u] + (p.z - l) * 0.25; red[i / 2u] = red[i / 2u] + (p.x - l) * 0.25;
    } }
    nv[y * row + g.x] = luma[0]; nv[(y + 1u) * row + g.x] = luma[1];
    var o = 0u;
    for (var i = 0u; i < 2u; i = i + 1u) {
        let b = u32(clamp(blue[i] * (224.0 / 255.0 / 1.8556) + 128.5, 16.0, 240.0)); let r = u32(clamp(red[i] * (224.0 / 255.0 / 1.5748) + 128.5, 16.0, 240.0));
        o = o | ((b | (r << 8u)) << (i * 16u));
    }
    nv[(c.h + g.y) * row + g.x] = o;
}
fn colour(x: i32, y: i32) -> vec2<f32> {
    let i = (c.h + u32(clamp(y, 0, i32(c.h / 2u) - 1))) * c.w + u32(clamp(x, 0, i32(c.w / 2u) - 1)) * 2u; let v = nv[i / 4u] >> ((i & 2u) * 8u);
    return vec2<f32>(f32(v & 255u), f32((v >> 8u) & 255u));
}
@compute @workgroup_size(8, 8)
fn unpack(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= c.w || g.y >= c.h) { return; }
    let i = g.y * c.w + g.x; let l = (f32((nv[i / 4u] >> ((i & 3u) * 8u)) & 255u) - 16.0) * (255.0 / 219.0);
    let x = i32(g.x / 2u); let y = i32(g.y / 2u); let sx = select(1, -1, (g.x & 1u) == 0u); let sy = select(1, -1, (g.y & 1u) == 0u);
    let q = (colour(x, y) * 0.5625 + (colour(x + sx, y) + colour(x, y + sy)) * 0.1875 + colour(x + sx, y + sy) * 0.0625 - 128.0) * (255.0 / 224.0);
    let r = l + 1.5748 * q.y; let b = l + 1.8556 * q.x; let v = vec3<f32>(r, (l - 0.2126 * r - 0.0722 * b) / 0.7152, b);
    let o = vec3<u32>(clamp(v + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));
    picture[c.at + i] = o.x | (o.y << 8u) | (o.z << 16u) | 0xFF000000u;
}
)wgsl";
    }
    // for pictures of pw x ph (as large as they are kept) in `picture`
    bool room(std::uint32_t pw, std::uint32_t ph, WGPUBuffer picture) {
        if (!unpack) {
            WGPUBindGroupLayoutEntry e[3];
            for (std::uint32_t i = 0; i < 3; ++i) e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, e[i].binding = i, e[i].visibility = WGPUShaderStage_Compute, e[i].buffer.type = i == 2 ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_Storage;
            WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            ld.entryCount = 3, ld.entries = e, layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
            WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            pd.bindGroupLayoutCount = 1, pd.bindGroupLayouts = &layout;
            WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(g_device, &pd);
            WGPUShaderModule module = module_of(text());
            pack = program_of(module, pl, "pack"), unpack = pack ? program_of(module, pl, "unpack") : nullptr;
            wgpuPipelineLayoutRelease(pl);
            if (module) wgpuShaderModuleRelease(module);
            words = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
            if (!unpack || !words) return unpack = nullptr, false;
        }
        const std::uint64_t need = static_cast<std::uint64_t>(pw) * ph * 3 / 2;
        if (nv && bytes == need && of == picture) return true;
        if (group) wgpuBindGroupRelease(group), group = nullptr;
        if (nv && bytes != need) wgpuBufferRelease(nv), nv = nullptr;
        if (!nv) nv = make_buffer(need, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
        if (!nv) return false;
        bytes = need, of = picture;
        const WGPUBuffer b[3] = {picture, nv, words};
        WGPUBindGroupEntry e[3];
        for (std::uint32_t i = 0; i < 3; ++i) e[i] = WGPU_BIND_GROUP_ENTRY_INIT, e[i].binding = i, e[i].buffer = b[i], e[i].size = i == 2 ? 16 : WGPU_WHOLE_SIZE;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = layout, d.entryCount = 3, d.entries = e;
        return (group = wgpuDeviceCreateBindGroup(g_device, &d)) != nullptr;
    }
    void run(WGPUCommandEncoder enc, bool in, std::uint32_t pw, std::uint32_t ph, std::uint32_t at) {   // in: from the file to the card
        const std::uint32_t v[4] = {pw, ph, at, 0};
        wgpuQueueWriteBuffer(g_queue, words, 0, v, sizeof v);
        run_on(enc, group, in ? unpack : pack, in ? pw : pw / 4, in ? ph : ph / 2);
    }
} colours;
}
