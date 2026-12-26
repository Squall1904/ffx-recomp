// Final Fantasy X's films in HD (included by gpu.cpp). They are MPEG-2 pictures of 640 x 416, 25 a second, that the processor puts straight into the shown buffer, full of the noise of the
// blocks they are packed in. Each of them goes once through a network that makes it four times as wide and high (hd_gpu.cpp with the numbers of hd-films.net, taught on pictures with such
// noise), or, on a card without the time for that, through a small one (Little) that makes it twice as large. A network by itself sees another detail in the noise of every picture, and
// what it adds trembles. So each picture is followed from the one before it (Follow: `search` finds where every part of it was), and
//   - the network gets what the pictures show together, with less noise than any of them has (gather, give);
//   - what it made of the picture before, moved to where things are now, stays for as long as it fits what is there now (stay).
// The European films come from films of 30 pictures a second, for a television that shows 50 half pictures a second (the odd lines, then the even ones): five of the disc's pictures are six of the
// film's, 0 0 | 1 1 | 2 3 | 3 4 | 4 5 (odd | even lines), and everything that moves looks like a comb in three of the five. The film's own pictures are put together again out of the lines they were
// taken apart into (lay, Frame): two of the six are there as they are, two are the even lines of one of the disc's pictures and the odd ones of the next, whole and exact however fast things move, and of
// two there is only one half: what is between its lines comes from the picture before where that fits (gather), and from the lines themselves elsewhere. All six are shown, each at its own time, 30 a second
// (a card without the time for that: the five). Where in a five the film is: it begins with the first, and what the pictures show has the last word (Five).
// Where things move slowly the disc has no comb any more: what makes its pictures small has mixed the two moments, and lines put together would bring one in. So every part of a picture is put together
// or left as it is, whichever has less of a comb (shares), and such a scene is shown at the disc's own pace: its pictures are of the moments 0, 1, 2 1/2, 3 1/2, 4 1/2.
// Until that is known, or in a film that is not made that way, a picture with the lines of two moments is taken apart, one half is followed to the other, and they are put together again halfway
// between the two (apart, together): that only works while things move slowly.
// They are shown four vblanks after the game shows them (the sound that goes with them waits some 80 ms in the sound card's queue anyway), so each picture can be made before it is due,
// a part of it after each picture that goes to the screen. What is on the screen never waits for the network: a picture that is late leaves the one before in its place, and until the
// first one is ready the film is shown as the disc has it, softened. `put` writes over the picture the display program left in the scratch buffer, every pixel of it a block of
// g_scale x g_scale; a block that is not of one colour was drawn over the film (a subtitle) and stays.
// A film that was made HD beforehand (film_all.inc, film_kept.inc) comes from the disk instead, on any card.
void mid_show(double at, double v);
namespace film {
constexpr std::uint32_t kPad = 8, kPics = 6, kSentW = 1024, kSentH = 1024;
constexpr double kLate = 4;               // vblanks behind the game
constexpr double kFollowMs = 2.5;         // what following a picture takes a card that has the time for the big network, about
struct Plan { bool run = false, take = false; std::uint32_t words[12] = {}; } plan;   // (words: F, below)
constexpr std::uint32_t kSlots = 4, kFrames = 16;
int level = 0;                            // 0 as the game shows them, 1 in HD
bool by_time = false;                     // the network is the one this card has the time for
bool by_files = false;                    // the film that plays was made beforehand: its pictures come from the disk (film_kept.inc)
std::uint32_t own_times = 0;              // ... and `times` as the card makes the others
bool stepped_down = false;                // the game fell behind in a film (falls_behind): no better one again until the next start
std::uint32_t times = 0;                  // ... this many times as wide and high: 4 through the big network, 2 through the small one, 0 as they are
double net_ms = 0;                        // a picture through the big one, about
std::uint64_t made = 0;
struct Slot { std::uint64_t id = 0; bool ready = false; } slots[kSlots];   // the made pictures in `shown`, by the Frame they are
int newest = -1;                          // ... the last one made: the next one follows it
std::uint64_t on_screen = 0;              // ... and the one shown (0: none of them)
std::uint64_t due = 0;                    // the one that belongs on the screen now
std::uint32_t w = 0, h = 0;               // the size the buffers are for
WGPUBuffer pics = nullptr, small = nullptr, big = nullptr, shown = nullptr, words = nullptr, words2 = nullptr, scratch_of = nullptr;
WGPUBindGroupLayout layout = nullptr;
WGPUBindGroup group = nullptr, group2 = nullptr;   // (2: the picture being made)
WGPUComputePipeline take = nullptr, lay = nullptr, put = nullptr;
hdgpu::Net net;                           // the big network
std::uint64_t showing = 0;                // the vblank at which a film's picture was shown last

// The disc's pictures as they come
constexpr int kPartSide = 16;             // (as in lay)
struct Pic {
    std::uint64_t serial = 0;
    double at = -100;                     // the vblank it came on
    int moved = 0, own = 0, field = 0;    // pixels that are not as in the picture before; how much of a comb there is in them; and how much between lines of the same half
    int woven = 0;                        // ... and how much with the even lines of the picture before and the odd ones of this
    struct Part { int own = 0, field = 0, woven = 0; };
    std::vector<Part> parts;              // the same three by squares of kPartSide, across and down
    bool mixed = false;                   // the lines of two moments
    bool taken = false;                   // in `pics`
    int number = -1;                      // which one of the film it is, if that is kept on the disk
    std::vector<std::uint8_t> green;
} ring[kPics];
std::uint64_t serial = 100;               // of the newest
float combs[5] = {};                      // how much of a comb the last ones were
int combs_n = 0;
// The film's pictures out of the disc's
struct Frame {
    std::uint64_t id = 0, pic = 0;        // counted on through all films; the disc's picture it comes from
    double at = 0;                        // the vblank it belongs to, as the game counts
    enum { whole, woven, odd, even, two } lines = whole;   // the picture's own; its odd ones with the even ones of the picture before; its odd ones, its even ones alone; those of two moments
    int number = -1;                      // which one of the film's files it is, if they are kept on the disk
} frames[kFrames];
std::uint64_t last_frame = 100, first_frame = 101;   // the newest; the first of this film
bool six_of_five = false;                 // this card has the time for all of the film's pictures, 30 a second
int told_five = -1;                       // (film_all.inc: one picture for each of the disc's) which of a five the next one is, if the film has gone by fives from its first one on
bool apart_now = true;                    // the two halves of this scene's pictures are of two moments, for all to see (or already mixed: things move slowly)
// Which picture of a five the newest is, 0 to 4, or 5 for a film that is not made that way: how much speaks for each of them
struct Five {
    float of[6] = {};
    int now = -1;                         // -1: not known yet
    void begin(int place) { std::fill(of, of + 6, 0.0f), now = place; if (place >= 0) of[place] = 2.5f; }
    void next() {                         // another picture
        const float last = of[4];
        for (int k = 4; k > 0; --k) of[k] = of[k - 1];
        of[0] = last;
        if (now >= 0 && now < 5) now = (now + 1) % 5;
    }
    void see(const Pic &n, float area) {
        if (static_cast<float>(n.moved) > area * 0.004f) {
            const float rest = static_cast<float>(n.field) + 150.0f, own = (static_cast<float>(n.own) + 60.0f) / rest, wove = (static_cast<float>(n.woven) + 60.0f) / rest;
            // Whole for certain: no comb in it, where lines of two pictures would show one. (Things that move slowly show none either way: what was known before stays.)
            const float sure = n.mixed ? own > 1.0f ? 1.0f : own > 0.75f ? 0.5f : 0.0f : own > 0.6f ? 0.0f : wove > 2.5f ? 1.0f : wove > 1.5f ? 0.5f : 0.0f;
            if (sure > 0) for (int k = 0; k < 6; ++k) of[k] = of[k] * 0.92f + (n.mixed == (k >= 2 && k < 5) ? sure : -sure);
            if (n.mixed && own > 0.9f) {
                const bool fits = wove < own * 0.6f, not_ = wove > own * 0.8f;   // (the even lines of the picture before belong to the odd ones of this)
                for (int k = 2; k < 5; ++k) of[k] += k == 2 ? (fits ? -1.0f : not_ ? 1.0f : 0.0f) : (fits ? 1.0f : not_ ? -1.0f : 0.0f);
            }
            for (float &v : of) v = std::clamp(v, -6.0f, 6.0f);
        }
        int best = 0;
        for (int k = 1; k < 6; ++k) if (of[k] > of[best]) best = k;
        float second = -99;
        for (int k = 0; k < 6; ++k) if (k != best) second = std::max(second, of[k]);
        if (now < 0 ? of[best] > second + 1.5f : best != now && of[best] > of[now] + 3.0f) now = best;
    }
} five;
std::uint64_t key_seen = 0;
// What the processor sends, its green, by the buffer it goes to
struct Sent { std::uint32_t dbp = ~0u, dbw = 0, rows = 32; std::uint64_t used = 0; std::vector<std::uint8_t> green; } sent[4];
std::uint64_t sent_uses = 0;
double show_at = -1, show_v = 0;          // (60 pictures a second: the picture under way and the time of this refresh)
bool tells() { static const bool on = os::env("PS2_FILM_LOG") == "1"; return on; }

const char *text() {
    return R"wgsl(
struct F { w: u32, h: u32, scale: u32, at: u32, here: u32, soft: u32, net: u32, now: u32, iw: u32, ih: u32, x0: u32, x1: u32 }
@group(0) @binding(0) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(1) var<storage, read_write> pics: array<u32>;
@group(0) @binding(2) var<storage, read_write> small: array<u32>;
@group(0) @binding(3) var<storage, read_write> shown: array<u32>;
@group(0) @binding(4) var<uniform> p: F;
fn rgb(c: u32) -> vec3<f32> { return vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u)); }
fn word(v: vec3<f32>) -> u32 { let c = vec3<u32>(clamp(v + 0.5, vec3<f32>(0.0), vec3<f32>(255.0))); return c.x | (c.y << 8u) | (c.z << 16u) | 0xFF000000u; }
// the picture on the screen, small again
@compute @workgroup_size(8, 8)
fn take(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= p.w || g.y >= p.h) { return; }
    var sum = vec3<f32>();
    for (var j = 0u; j < p.scale; j = j + 1u) { for (var i = 0u; i < p.scale; i = i + 1u) { sum = sum + rgb(scratch[p.at + (g.y * p.scale + j) * p.w * p.scale + g.x * p.scale + i]); } }
    pics[p.here + g.y * p.w + g.x] = word(sum / f32(p.scale * p.scale));
}
// one of the film's pictures out of the disc's (Frame::lines in x1; the picture before is at x0), with a border
fn sent(at: u32, x: i32, y: i32) -> vec3<f32> { return rgb(pics[at + u32(clamp(y, 0, i32(p.h) - 1)) * p.w + u32(clamp(x, 0, i32(p.w) - 1))]); }
// ... a line of it, put together: of the two pictures, or between two lines of the one half there is
fn joined(x: i32, y: i32) -> vec3<f32> {
    if (p.x1 == 1u) { return sent(select(p.x0, p.here, (y & 1) == 1), x, y); }
    let one = i32(select(0u, 1u, p.x1 == 2u)); if ((y & 1) == one) { return sent(p.here, x, y); }
    return (sent(p.here, x, max(y - 1, one)) + sent(p.here, x, min(y + 1, i32(p.h) - 2 + one))) * 0.5;
}
// ... and how much of that there is in this place, the rest being the disc's own (shares: squares of 16; the table is at p.soft)
fn share(x: i32, y: i32) -> f32 {
    let n = vec2<i32>(i32((p.w + 15u) / 16u), i32((p.h + 15u) / 16u)); let f = clamp((vec2<f32>(f32(x), f32(y)) + 0.5) / 16.0 - 0.5, vec2<f32>(0.0), vec2<f32>(n - 1));
    let a = min(vec2<i32>(f), n - 2); let t = f - vec2<f32>(a); let i = p.soft + u32(a.y * n.x + a.x); let j = i + u32(n.x);
    return mix(mix(bitcast<f32>(pics[i]), bitcast<f32>(pics[i + 1u]), t.x), mix(bitcast<f32>(pics[j]), bitcast<f32>(pics[j + 1u]), t.x), t.y);
}
fn laid(x: i32, y_: i32, s: f32) -> vec3<f32> { let y = clamp(y_, 0, i32(p.h) - 1); return mix(sent(p.here, x, y), joined(x, y), s); }
@compute @workgroup_size(8, 8)
fn lay(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= p.iw || g.y >= p.ih) { return; }
    let x = clamp(i32(g.x) - 8, 0, i32(p.w) - 1); let y = clamp(i32(g.y) - 8, 0, i32(p.h) - 1); var v = sent(p.here, x, y);
    if (p.x1 != 0u) {
        // The disc keeps one line of colour for two of the picture, so its colours are of two moments still: those of the lines around, too. And what the disc leaves out to be small takes some of
        // each line to the ones beside it, of another moment: where things move, a comb that is left goes the same way.
        let grey = vec3<f32>(0.299, 0.587, 0.114); let e = y & ~1; let s = share(x, y);
        v = laid(x, y, s); let a = laid(x, y - 1, s); let b = laid(x, y + 1, s); let m = (a + v * 2.0 + b) * 0.25;
        let i = dot(a - v, grey); let j = dot(b - v, grey); let comb = select(0.0, min(abs(i), abs(j)), i * j > 0.0); let moves = abs(dot(sent(p.here, x, e) - sent(p.x0, x, e), grey));
        v = m + dot(v - m, grey) * (1.0 - smoothstep(2.0, 8.0, comb) * smoothstep(4.0, 12.0, moves) * select(1.0, 1.0 - smoothstep(0.95, 1.0, s), p.x1 > 1u));   // (one half alone has none)
    }
    small[g.y * p.iw + g.x] = word(v);
}
fn large(x: i32, y: i32) -> vec3<f32> { return rgb(shown[p.now + u32(clamp(y, 0, i32(p.h * p.net) - 1)) * p.w * p.net + u32(clamp(x, 0, i32(p.w * p.net) - 1))]); }
fn cubic(f: f32) -> vec4<f32> { return vec4<f32>(((2.0 - f) * f - 1.0) * f, (3.0 * f - 5.0) * f * f + 2.0, ((4.0 - 3.0 * f) * f + 1.0) * f, (f - 1.0) * f * f) * 0.5; }
fn crisp(fx: f32, fy: f32) -> vec3<f32> {
    let x = floor(fx); let y = floor(fy); let a = cubic(fx - x); let b = cubic(fy - y);
    var v = vec3<f32>(); var lo = vec3<f32>(255.0); var hi = vec3<f32>();
    for (var j = 0; j < 4; j = j + 1) { for (var i = 0; i < 4; i = i + 1) {
        let c = large(i32(x) - 1 + i, i32(y) - 1 + j); v = v + c * a[i] * b[j];
        if ((i == 1 || i == 2) && (j == 1 || j == 2)) { lo = min(lo, c); hi = max(hi, c); }
    } }
    return clamp(v, lo, hi);
}
fn curve(f: f32) -> vec4<f32> { let g = 1.0 - f; return vec4<f32>(g * g * g, 3.0 * f * f * f - 6.0 * f * f + 4.0, 3.0 * g * g * g - 6.0 * g * g + 4.0, f * f * f) / 6.0; }
fn soft(fx: f32, fy: f32) -> vec3<f32> {   // (as display_smooth, gs.wgsl)
    let x = floor(fx); let y = floor(fy); let a = curve(fx - x); let b = curve(fy - y);
    var v = vec3<f32>();
    for (var j = 0; j < 4; j = j + 1) { for (var i = 0; i < 4; i = i + 1) {
        v = v + rgb(pics[p.soft + u32(clamp(i32(y) - 1 + j, 0, i32(p.h) - 1)) * p.w + u32(clamp(i32(x) - 1 + i, 0, i32(p.w) - 1))]) * a[i] * b[j];
    } }
    return v;
}
@compute @workgroup_size(8, 8)
fn put(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= p.w || g.y >= p.h) { return; }
    let row = p.w * p.scale; let base = p.at + g.y * p.scale * row + g.x * p.scale;
    let c = scratch[base] & 0xFFFFFFu;
    for (var j = 0u; j < p.scale; j = j + 1u) { for (var i = 0u; i < p.scale; i = i + 1u) { if ((scratch[base + j * row + i] & 0xFFFFFFu) != c) { return; } } }
    let step = f32(max(p.net, 1u)) / f32(p.scale);
    for (var j = 0u; j < p.scale; j = j + 1u) {
        let fy = (f32(g.y * p.scale + j) + 0.5) * step - 0.5; let y = i32(floor(fy)); let ty = fy - f32(y);
        for (var i = 0u; i < p.scale; i = i + 1u) {
            let fx = (f32(g.x * p.scale + i) + 0.5) * step - 0.5; let x = i32(floor(fx)); let tx = fx - f32(x);
            var v: vec3<f32>;
            if (p.net == 0u) { v = soft(fx, fy); }
            else if (step < 1.0) { v = crisp(fx, fy); }
            else {
                v = large(x, y);
                if (tx > 0.0 || ty > 0.0) { v = mix(mix(v, large(x + 1, y), tx), mix(large(x, y + 1), large(x + 1, y + 1), tx), ty); }
            }
            scratch[base + j * row + i] = word(v);
        }
    }
}
)wgsl";
}

// The small network, for the cards that have no time for the big one: ArtCNN C4F16 DN (film_net.inc), seven layers of 16 numbers a pixel, on the grey of the picture; the colours are the
// picture's own, and so is the picture where it is even. It makes a picture twice as wide and high in about a hundredth of the big one's work.
#include "film_net.inc"
struct Little {
    WGPUBuffer f[3] = {}, weights = nullptr, sizes = nullptr;
    WGPUBindGroup g[7] = {};
    WGPUBindGroupLayout layout = nullptr;
    WGPUComputePipeline enter = nullptr, layer = nullptr, leave = nullptr;
    std::uint32_t w = 0, h = 0;
    static constexpr std::uint32_t kStride = 9472, kMats = 145;
    static const char *text() {
        return R"wgsl(
struct L { w: u32, h: u32, pw: u32, plain: u32 }
@group(0) @binding(0) var<storage, read_write> source: array<vec2<u32>>;
@group(0) @binding(1) var<storage, read_write> made: array<vec2<u32>>;
@group(0) @binding(2) var<storage, read_write> begun: array<vec2<u32>>;
@group(0) @binding(3) var<storage, read_write> small: array<u32>;
@group(0) @binding(4) var<storage, read_write> big: array<u32>;
@group(0) @binding(5) var<uniform> k: array<mat4x4<f32>, 145>;
@group(0) @binding(6) var<uniform> l: L;
var<workgroup> near: array<vec4<f32>, 400>;   // 10 x 10 pixels
fn rgb(c: u32) -> vec3<f32> { return vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u)); }
fn word(v: vec3<f32>) -> u32 { let c = vec3<u32>(clamp(v + 0.5, vec3<f32>(0.0), vec3<f32>(255.0))); return c.x | (c.y << 8u) | (c.z << 16u) | 0xFF000000u; }
fn grey(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }
fn full(q: vec2<u32>) -> vec4<f32> { return vec4<f32>(unpack2x16float(q.x), unpack2x16float(q.y)); }
fn half(v: vec4<f32>) -> vec2<u32> { return vec2<u32>(pack2x16float(v.xy), pack2x16float(v.zw)); }
fn there(x: i32, y: i32) -> bool { return x >= 0 && y >= 0 && x < i32(l.w) && y < i32(l.h); }
// the grey of the picture -> 16 numbers a pixel
@compute @workgroup_size(8, 8)
fn enter(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= l.w || g.y >= l.h) { return; }
    var o = k[36];
    for (var t = 0u; t < 9u; t = t + 1u) {
        let x = i32(g.x + t % 3u) - 1; let y = i32(g.y + t / 3u) - 1;
        if (there(x, y)) { o = o + k[t] * (grey(rgb(small[u32(y) * l.w + u32(x)])) / 255.0); }
    }
    let at = (g.y * l.w + g.x) * 4u;
    for (var i = 0u; i < 4u; i = i + 1u) { made[at + i] = half(o[i]); }
}
fn fetch(wg: vec3<u32>, li: u32) {
    for (var n = li; n < 100u; n = n + 64u) {
        let x = i32(wg.x * 8u + n % 10u) - 1; let y = i32(wg.y * 8u + n / 10u) - 1; let ok = there(x, y);
        for (var i = 0u; i < 4u; i = i + 1u) { var v = vec4<f32>(); if (ok) { v = full(source[(u32(y) * l.w + u32(x)) * 4u + i]); } near[n * 4u + i] = v; }
    }
}
@compute @workgroup_size(8, 8)
fn layer(@builtin(workgroup_id) wg: vec3<u32>, @builtin(local_invocation_id) at: vec3<u32>, @builtin(local_invocation_index) li: u32) {
    fetch(wg, li);
    workgroupBarrier();
    let g = wg.xy * 8u + at.xy;
    if (g.x >= l.w || g.y >= l.h) { return; }
    var o = k[144];
    for (var t = 0u; t < 9u; t = t + 1u) {
        let q = ((at.y + t / 3u) * 10u + at.x + t % 3u) * 4u; let m = t * 16u;
        let a = near[q]; let b = near[q + 1u]; let c = near[q + 2u]; let d = near[q + 3u];
        o[0] = o[0] + k[m] * a + k[m + 1u] * b + k[m + 2u] * c + k[m + 3u] * d;
        o[1] = o[1] + k[m + 4u] * a + k[m + 5u] * b + k[m + 6u] * c + k[m + 7u] * d;
        o[2] = o[2] + k[m + 8u] * a + k[m + 9u] * b + k[m + 10u] * c + k[m + 11u] * d;
        o[3] = o[3] + k[m + 12u] * a + k[m + 13u] * b + k[m + 14u] * c + k[m + 15u] * d;
    }
    let to = (g.y * l.w + g.x) * 4u;
    for (var i = 0u; i < 4u; i = i + 1u) {
        var v = o[i];
        if (l.plain != 0u) { v = v + full(begun[to + i]); } else { v = max(v, vec4<f32>(0.0)); }
        made[to + i] = half(v);
    }
}
// -> four greys a pixel, with the picture's own colours: 2 x 2 pixels
@compute @workgroup_size(8, 8)
fn leave(@builtin(workgroup_id) wg: vec3<u32>, @builtin(local_invocation_id) at: vec3<u32>, @builtin(local_invocation_index) li: u32) {
    fetch(wg, li);
    workgroupBarrier();
    let g = wg.xy * 8u + at.xy;
    if (g.x < 8u || g.y < 8u || g.x >= l.w - 8u || g.y >= l.h - 8u || g.x - 8u >= l.pw) { return; }
    var o = k[36][0];
    for (var t = 0u; t < 9u; t = t + 1u) {
        let q = ((at.y + t / 3u) * 10u + at.x + t % 3u) * 4u; let m = t * 4u;
        o = o + k[m] * near[q] + k[m + 1u] * near[q + 1u] + k[m + 2u] * near[q + 2u] + k[m + 3u] * near[q + 3u];
    }
    // the colours, and the picture where it is even: the noise of the film's blocks is no detail (a smooth curve through the 3 x 3 pixels around)
    var c: array<vec3<f32>, 9>;
    var lo = 255.0; var hi = 0.0;
    for (var i = 0u; i < 9u; i = i + 1u) { c[i] = rgb(small[(g.y + i / 3u - 1u) * l.w + g.x + i % 3u - 1u]); let y = grey(c[i]); lo = min(lo, y); hi = max(hi, y); }
    let part = smoothstep(8.0, 28.0, hi - lo);
    for (var i = 0u; i < 4u; i = i + 1u) {
        let dx = i & 1u; let dy = i >> 1u;
        let near_ = vec3<f32>(0.28125, 0.6875, 0.03125); let far_ = near_.zyx; let a = select(near_, far_, dx == 1u); let b = select(near_, far_, dy == 1u);
        var v = vec3<f32>();
        for (var j = 0u; j < 9u; j = j + 1u) { v = v + c[j] * a[j % 3u] * b[j / 3u]; }
        big[((g.y - 8u) * 2u + dy) * l.pw * 2u + (g.x - 8u) * 2u + dx] = word(v + (clamp(o[i], 0.0, 1.0) * 255.0 - grey(v)) * part);
    }
}
)wgsl";
    }
    static float number(std::uint32_t v) {   // a 16-bit float
        const std::uint32_t e = (v >> 10) & 31u, m = v & 1023u;
        const float a = e ? std::ldexp(static_cast<float>(1024u + m), static_cast<int>(e) - 25) : std::ldexp(static_cast<float>(m), -24);
        return v & 0x8000u ? -a : a;
    }
    bool init() {
        if (leave) return true;
        WGPUBindGroupLayoutEntry e[7];
        for (std::uint32_t i = 0; i < 7; ++i) e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, e[i].binding = i, e[i].visibility = WGPUShaderStage_Compute, e[i].buffer.type = i >= 5 ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_Storage;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 7, ld.entries = e, layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
        src.code = WGPUStringView{text(), WGPU_STRLEN};
        WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &src.chain;
        WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
        WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pd.bindGroupLayoutCount = 1, pd.bindGroupLayouts = &layout;
        WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(g_device, &pd);
        const auto program = [&](const char *entry) {
            WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            cd.layout = pl, cd.compute.module = module, cd.compute.entryPoint = WGPUStringView{entry, WGPU_STRLEN};
            return module ? wgpuDeviceCreateComputePipeline(g_device, &cd) : nullptr;
        };
        enter = program("enter"), layer = program("layer"), leave = program("leave");
        wgpuPipelineLayoutRelease(pl);
        if (module) wgpuShaderModuleRelease(module);
        weights = make_buffer(7ull * kStride, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst), sizes = make_buffer(7 * 256, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        if (!enter || !layer || !leave || !weights || !sizes) return leave = nullptr, false;
        std::vector<float> all(7 * kStride / 4, 0.0f);
        std::size_t at = 0;
        for (int i = 0; i < 7; ++i)
            for (std::uint32_t k = 0; k < (i == 0 || i == 6 ? 37u : kMats) * 16; ++k, ++at) all[i * kStride / 4 + k] = number((kLittleNet[at / 2] >> (at % 2 * 16)) & 0xFFFFu);
        wgpuQueueWriteBuffer(g_queue, weights, 0, all.data(), all.size() * 4);
        return true;
    }
    // pictures of nw x nh with their border, of `in`, into `out` (without it, pw a row before it is made larger)
    bool room(std::uint32_t nw, std::uint32_t nh, std::uint32_t pw, WGPUBuffer in, WGPUBuffer out) {
        if (!init()) return false;
        if (nw != w || nh != h) {
            for (WGPUBuffer &b : f) { if (b) wgpuBufferRelease(b); b = make_buffer(static_cast<std::uint64_t>(nw) * nh * 32, WGPUBufferUsage_Storage); if (!b) return w = h = 0, false; }
            w = nw, h = nh;
        }
        static const int from[7] = {1, 0, 1, 2, 1, 2, 1}, to[7] = {0, 1, 2, 1, 2, 1, 2};   // (the first layer's stay in f[0] until the sixth adds them)
        for (int i = 0; i < 7; ++i) {
            const std::uint32_t v[4] = {w, h, pw, i == 5 ? 1u : 0u};
            wgpuQueueWriteBuffer(g_queue, sizes, i * 256ull, v, sizeof v);
            const WGPUBuffer b[7] = {f[from[i]], f[to[i]], f[3 - from[i] - to[i]], in, out, weights, sizes};
            WGPUBindGroupEntry e[7];
            for (std::uint32_t k = 0; k < 7; ++k) e[k] = WGPU_BIND_GROUP_ENTRY_INIT, e[k].binding = k, e[k].buffer = b[k], e[k].offset = k == 5 ? static_cast<std::uint64_t>(i) * kStride : k == 6 ? i * 256ull : 0, e[k].size = k == 5 ? kMats * 64ull : k == 6 ? 16 : WGPU_WHOLE_SIZE;
            WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            d.layout = layout, d.entryCount = 7, d.entries = e;
            if (g[i]) wgpuBindGroupRelease(g[i]);
            if (!(g[i] = wgpuDeviceCreateBindGroup(g_device, &d))) return false;
        }
        return true;
    }
    void encode(WGPUCommandEncoder enc) const {
        for (int i = 0; i < 7; ++i) {
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
            wgpuComputePassEncoderSetPipeline(pass, i == 0 ? enter : i == 6 ? leave : layer);
            wgpuComputePassEncoderSetBindGroup(pass, 0, g[i], 0, nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(pass, (w + 7) / 8, (h + 7) / 8, 1);
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
        }
    }
    double speed() {   // ms for a film's picture on this card (an idle card runs slowly at first)
        WGPUBuffer in = make_buffer(656ull * 432 * 4, WGPUBufferUsage_Storage), out = make_buffer(640ull * 416 * 16, WGPUBufferUsage_Storage);
        double best = 1e9, all = 0;
        if (in && out && room(656, 432, 640, in, out))
            for (int i = 0; i < 40 && all < 200; ++i) {
                const auto t = std::chrono::steady_clock::now();
                WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
                encode(enc);
                WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
                wgpuQueueSubmit(g_queue, 1, &cmd);
                wgpuCommandBufferRelease(cmd), wgpuCommandEncoderRelease(enc);
                wgpuDevicePoll(g_device, true, nullptr);
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
                if (i) best = std::min(best, ms);
                all += ms;
            }
        for (WGPUBindGroup &q : g) if (q) wgpuBindGroupRelease(q), q = nullptr;
        if (in) wgpuBufferRelease(in);
        if (out) wgpuBufferRelease(out);
        return best;
    }
} little;


WGPUShaderModule module_of(const char *code) {
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = WGPUStringView{code, WGPU_STRLEN};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &src.chain;
    return wgpuDeviceCreateShaderModule(g_device, &md);
}
WGPUComputePipeline program_of(WGPUShaderModule module, WGPUPipelineLayout pl, const char *entry) {
    WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cd.layout = pl, cd.compute.module = module, cd.compute.entryPoint = WGPUStringView{entry, WGPU_STRLEN};
    return module ? wgpuDeviceCreateComputePipeline(g_device, &cd) : nullptr;
}

void run_on(WGPUCommandEncoder enc, WGPUBindGroup g, WGPUComputePipeline p, std::uint32_t x, std::uint32_t y, const WGPUPassTimestampWrites *tw = nullptr) {
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    cd.timestampWrites = tw;
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    wgpuComputePassEncoderSetPipeline(pass, p);
    wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, (x + 7) / 8, (y + 7) / 8, 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
}
#include "film_kept.inc"

// A picture and the one before it. What it keeps from one picture to the next: the grey of both in four sizes (where the next one is looked for), what they show together, twice as large,
// and what was made of them (`shown`).
struct Follow {
    enum { paint, apart, together, back, half, search, calm, spread, fits, trust, gather, give, stay, kPrograms };
    struct T {
        std::uint32_t w, h, iw, ih, n, first, before, after, lw, lh, now, old, cw, ch, cells, calmed, coarse, ccw, cch, finer, gather_now, gather_old, dense, same, sure;
        float join, hold;
        std::uint32_t x;
    };
    static_assert(sizeof(T) == 112);
    struct Step { int program; std::uint32_t x, y; };
    static constexpr std::uint32_t kStride = 256, kMost = 48;
    WGPUBindGroupLayout layout = nullptr;
    WGPUComputePipeline program[kPrograms] = {};
    WGPUBuffer grey = nullptr, flow = nullptr, good = nullptr, both = nullptr, fine = nullptr, steps = nullptr;
    WGPUBindGroup group = nullptr;
    std::uint32_t w = 0, h = 0, n = 0, lw[4] = {}, lh[4] = {}, cw[4] = {}, ch[4] = {}, at[4][4] = {}, cells[4] = {}, calmed[4] = {}, dense = 0;
    int turn = 0;                         // which of the two greys (and of the two gathered pictures) is this picture's
    std::vector<Step> todo;               // for the picture under way; their numbers are in `steps`
    std::vector<std::uint8_t> numbers;
    static const char *text() {
        return R"wgsl(
// A film's picture and the one before it: where each part of it was, what both show together (more than either: the noise of the disc's blocks goes, and the steps of slanted edges), and
// after the network the same again, so that what the network adds stays the same from one picture to the next.
struct T { w: u32, h: u32, iw: u32, ih: u32, n: u32, first: u32, before: u32, after: u32, lw: u32, lh: u32, now: u32, old: u32, cw: u32, ch: u32, cells: u32, calmed: u32,
           coarse: u32, ccw: u32, cch: u32, finer: u32, gather_now: u32, gather_old: u32, dense: u32, same: u32, sure: u32, join: f32, hold: f32, x: u32 }
@group(0) @binding(0) var<storage, read_write> small: array<u32>;
@group(0) @binding(1) var<storage, read_write> grey: array<f32>;
@group(0) @binding(2) var<storage, read_write> flow: array<vec2<f32>>;
@group(0) @binding(3) var<storage, read_write> good: array<f32>;
@group(0) @binding(4) var<storage, read_write> both: array<vec2<u32>>;
@group(0) @binding(5) var<storage, read_write> fine: array<u32>;
@group(0) @binding(6) var<storage, read_write> big: array<u32>;
@group(0) @binding(7) var<storage, read_write> shown: array<u32>;
@group(0) @binding(8) var<uniform> t: T;
fn rgb(c: u32) -> vec3<f32> { return vec3<f32>(f32(c & 255u), f32((c >> 8u) & 255u), f32((c >> 16u) & 255u)); }
fn word(v: vec3<f32>) -> u32 { let c = vec3<u32>(clamp(v + 0.5, vec3<f32>(0.0), vec3<f32>(255.0))); return c.x | (c.y << 8u) | (c.z << 16u) | 0xFF000000u; }
fn src(x: i32, y: i32) -> vec3<f32> { return rgb(small[u32(clamp(y, 0, i32(t.h) - 1) + 8) * t.iw + u32(clamp(x, 0, i32(t.w) - 1) + 8)]); }
fn cubic(f: f32) -> vec4<f32> { return vec4<f32>(((2.0 - f) * f - 1.0) * f, (3.0 * f - 5.0) * f * f + 2.0, ((4.0 - 3.0 * f) * f + 1.0) * f, (f - 1.0) * f * f) * 0.5; }

// the grey of the picture, a little soft, and the same half as large three times
@compute @workgroup_size(8, 8)
fn paint(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.w || g.y >= t.h) { return; }
    var s = 0.0;
    for (var j = -1; j <= 1; j = j + 1) { for (var i = -1; i <= 1; i = i + 1) {
        s = s + dot(src(i32(g.x) + i, i32(g.y) + j), vec3<f32>(0.299, 0.587, 0.114)) * select(0.2095, 0.581, i == 0) * select(0.2095, 0.581, j == 0);
    } }
    grey[t.now + g.y * t.w + g.x] = s;
}
// a picture with the lines of two moments, taken apart: the even lines as one picture (now), the odd ones as another (old), in grey
fn line(x: i32, y: i32, odd: i32) -> vec3<f32> {
    let r = clamp(y, 0, i32(t.h) - 1);
    if ((r & 1) == odd) { return src(x, r); }
    return (src(x, select(r - 1, r + 1, r == 0)) + src(x, select(r + 1, r - 1, r == i32(t.h) - 1))) * 0.5;
}
@compute @workgroup_size(8, 8)
fn apart(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.w || g.y >= t.h) { return; }
    var a = vec3<f32>(); var b = vec3<f32>();
    for (var j = -1; j <= 1; j = j + 1) { for (var i = -1; i <= 1; i = i + 1) {
        let k = select(0.23, 0.54, i == 0) * select(0.23, 0.54, j == 0); a = a + line(i32(g.x) + i, i32(g.y) + j, 0) * k; b = b + line(i32(g.x) + i, i32(g.y) + j, 1) * k;
    } }
    let i = g.y * t.w + g.x; let c = vec3<f32>(0.299, 0.587, 0.114); grey[t.now + i] = dot(a, c); grey[t.old + i] = dot(b, c);
}
// the lines of one of the two at any place: xyz, and how near to a line of its own that is
fn some(p: vec2<f32>, odd: i32) -> vec4<f32> {
    let q = (p.y - f32(odd)) * 0.5; let j = floor(q); let f = q - j; let x = floor(p.x); let a = cubic(p.x - x); let r = i32(j) * 2 + odd; let top = i32(t.h) - 2 + odd; var v = vec3<f32>();
    for (var i = 0; i < 4; i = i + 1) { let xi = i32(x) - 1 + i; v = v + (src(xi, clamp(r, odd, top)) * (1.0 - f) + src(xi, clamp(r + 2, odd, top)) * f) * a[i]; }
    return vec4<f32>(v, 1.02 - 2.0 * min(f, 1.0 - f));
}
// ... and together again halfway between the two moments
@compute @workgroup_size(8, 8)
fn together(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.iw || g.y >= t.ih) { return; }
    let x = clamp(i32(g.x) - 8, 0, i32(t.w) - 1); let y = clamp(i32(g.y) - 8, 0, i32(t.h) - 1); let p = vec2<f32>(f32(x), f32(y));
    let v = flow[t.dense + u32(y) * t.w + u32(x)] * 0.5; let a = some(p - v, 0); let b = some(p + v, 1); let d = abs(a.xyz - b.xyz);
    let m = (a.xyz * a.w + b.xyz * b.w) / (a.w + b.w);
    fine[g.y * t.iw + g.x] = word(mix(m, line(x, y, 0), smoothstep(28.0, 64.0, max(d.x, max(d.y, d.z)))));   // (where they do not fit each other: one of them)
}
@compute @workgroup_size(8, 8)
fn back(@builtin(global_invocation_id) g: vec3<u32>) { if (g.x < t.iw && g.y < t.ih) { small[g.y * t.iw + g.x] = fine[g.y * t.iw + g.x]; } }
@compute @workgroup_size(8, 8)
fn half(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.lw || g.y >= t.lh) { return; }
    let at = t.finer + g.y * 2u * t.lw * 2u + g.x * 2u; let row = t.lw * 2u;
    grey[t.now + g.y * t.lw + g.x] = (grey[at] + grey[at + 1u] + grey[at + row] + grey[at + row + 1u]) * 0.25;
})wgsl"
               R"wgsl(
fn at(o: u32, x: i32, y: i32) -> f32 { return grey[o + u32(clamp(y, 0, i32(t.lh) - 1)) * t.lw + u32(clamp(x, 0, i32(t.lw) - 1))]; }
fn was(p: vec2<f32>) -> f32 {
    let f = floor(p); let a = p - f; let x = i32(f.x); let y = i32(f.y);
    return mix(mix(at(t.old, x, y), at(t.old, x + 1, y), a.x), mix(at(t.old, x, y + 1), at(t.old, x + 1, y + 1), a.x), a.y);
}
var<private> p_: array<f32, 64>;
var<private> dx: array<f32, 64>;
var<private> dy: array<f32, 64>;
fn off(o: vec2<f32>, v: vec2<f32>) -> f32 {   // how badly the patch at o fits v further on in the picture before (its mean does not count: a light that grows)
    var s = 0.0; var q = 0.0;
    for (var k = 0u; k < 64u; k = k + 1u) { let d = was(o + vec2<f32>(f32(k & 7u), f32(k >> 3u)) + v) - p_[k]; s = s + d; q = q + d * d; }
    return q / 64.0 - (s / 64.0) * (s / 64.0) * 0.75;
}
// each cell of 4 x 4, by the 8 x 8 pixels around it: from what the coarser picture found near here, then downhill
@compute @workgroup_size(8, 8)
fn search(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.cw || g.y >= t.ch) { return; }
    let x0 = i32(g.x) * 4 - 2; let y0 = i32(g.y) * 4 - 2; let o = vec2<f32>(f32(x0), f32(y0));
    var a = 0.0; var b = 0.0; var c = 0.0;
    for (var k = 0; k < 64; k = k + 1) {
        let x = x0 + (k & 7); let y = y0 + (k >> 3u);
        p_[k] = at(t.now, x, y); dx[k] = (at(t.now, x + 1, y) - at(t.now, x - 1, y)) * 0.5; dy[k] = (at(t.now, x, y + 1) - at(t.now, x, y - 1)) * 0.5;
        a = a + dx[k] * dx[k]; b = b + dx[k] * dy[k]; c = c + dy[k] * dy[k];
    }
    var v = vec2<f32>(); var best = off(o, v);
    if (t.coarse != 0xFFFFFFFFu) {
        let cx = (i32(g.x) * 2 - 1) >> 2u; let cy = (i32(g.y) * 2 - 1) >> 2u;   // (cells of 4 there are 8 here)
        for (var j = 0; j <= 1; j = j + 1) { for (var i = 0; i <= 1; i = i + 1) {
            let u = flow[t.coarse + u32(clamp((i32(g.y) >> 1u) + select(-j, j, (g.y & 1u) == 1u), 0, i32(t.cch) - 1)) * t.ccw + u32(clamp((i32(g.x) >> 1u) + select(-i, i, (g.x & 1u) == 1u), 0, i32(t.ccw) - 1))] * 2.0;
            let e = off(o, u); if (e < best - 0.02 || (i + j == 0 && e < best + 1.0)) { best = e; v = u; }
        } }
    }
    let start = v; let hold = 24.0; let det = (a + hold) * (c + hold) - b * b;
    for (var r = 0; r < 8; r = r + 1) {
        var m = 0.0; var d: array<f32, 64>;
        for (var k = 0u; k < 64u; k = k + 1u) { d[k] = was(o + vec2<f32>(f32(k & 7u), f32(k >> 3u)) + v) - p_[k]; m = m + d[k]; }
        m = m / 64.0 * 0.75; var gx = 0.0; var gy = 0.0;
        for (var k = 0u; k < 64u; k = k + 1u) { gx = gx + dx[k] * (d[k] - m); gy = gy + dy[k] * (d[k] - m); }
        gx = gx + hold * (v.x - start.x); gy = gy + hold * (v.y - start.y);
        let step = vec2<f32>((c + hold) * gx - b * gy, (a + hold) * gy - b * gx) / det;
        v = v - step; if (dot(step, step) < 0.0004) { break; }
    }
    let far = v - start; let e = off(o, v);
    if (dot(far, far) > 36.0 || !(e <= best)) { v = start; } else { best = e; }
    flow[t.cells + g.y * t.cw + g.x] = v; good[t.cells + g.y * t.cw + g.x] = 1.0 / (4.0 + max(best, 0.0));
}
// of the nine around, the one that is nearest to all of them
@compute @workgroup_size(8, 8)
fn calm(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.cw || g.y >= t.ch) { return; }
    var f: array<vec2<f32>, 9>; var s: array<f32, 9>;
    for (var k = 0; k < 9; k = k + 1) {
        let i = t.cells + u32(clamp(i32(g.y) + k / 3 - 1, 0, i32(t.ch) - 1)) * t.cw + u32(clamp(i32(g.x) + k % 3 - 1, 0, i32(t.cw) - 1));
        f[k] = flow[i]; s[k] = good[i] * select(1.0, 3.0, k == 4);
    }
    var v = f[4]; var best = 1.0e9;
    for (var k = 0; k < 9; k = k + 1) { var e = 0.0; for (var j = 0; j < 9; j = j + 1) { e = e + s[j] * length(f[k] - f[j]); } if (e < best) { best = e; v = f[k]; } }
    flow[t.calmed + g.y * t.cw + g.x] = v;
}
fn cell(x: i32, y: i32) -> vec2<f32> { return flow[t.calmed + u32(clamp(y, 0, i32(t.ch) - 1)) * t.cw + u32(clamp(x, 0, i32(t.cw) - 1))]; }
// each pixel: what lies between the four cells around it, or one of them where they do not agree (the edge of something that moves)
@compute @workgroup_size(8, 8)
fn spread(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.w || g.y >= t.h) { return; }
    let q = (vec2<f32>(f32(g.x), f32(g.y)) - 1.5) / 4.0; let f = floor(q); let a = q - f; let i = i32(f.x); let j = i32(f.y);
    var c: array<vec2<f32>, 5>;
    c[1] = cell(i, j); c[2] = cell(i + 1, j); c[3] = cell(i, j + 1); c[4] = cell(i + 1, j + 1);
    c[0] = mix(mix(c[1], c[2], a.x), mix(c[3], c[4], a.x), a.y);
    var v = c[0]; let wide = max(max(length(c[1] - v), length(c[2] - v)), max(length(c[3] - v), length(c[4] - v)));
    if (wide > 0.35) {
        var best = 1.0e9; let o = vec2<f32>(f32(g.x), f32(g.y));
        for (var k = 0; k < 5; k = k + 1) {
            var e = select(6.0, 0.0, k == 0);
            for (var y = -1; y <= 1; y = y + 1) { for (var x = -1; x <= 1; x = x + 1) { e = e + abs(at(t.now, i32(g.x) + x, i32(g.y) + y) - was(o + vec2<f32>(f32(x), f32(y)) + c[k])); } }
            if (e < best) { best = e; v = c[k]; }
        }
    }
    flow[t.dense + g.y * t.w + g.x] = v;
}
fn old2(x: i32, y: i32) -> vec3<f32> {
    let c = both[t.gather_old + u32(clamp(y, 0, i32(t.h) * 2 - 1)) * t.w * 2u + u32(clamp(x, 0, i32(t.w) * 2 - 1))]; return vec3<f32>(unpack2x16float(c.x), unpack2x16float(c.y).x);
}
// how much of the history fits here
@compute @workgroup_size(8, 8)
fn fits(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.w || g.y >= t.h) { return; }
    let i = g.y * t.w + g.x; let p = (vec2<f32>(f32(g.x), f32(g.y)) + flow[t.dense + i]) * 2.0 + 0.5; let f = floor(p); let a = p - f; let x = i32(f.x); let y = i32(f.y);
    let v = mix(mix(old2(x, y), old2(x + 1, y), a.x), mix(old2(x, y + 1), old2(x + 1, y + 1), a.x), a.y); let d = abs(v - src(i32(g.x), i32(g.y)));
    var lo = vec3<f32>(255.0); var hi = vec3<f32>();   // (near an edge the disc's noise is larger, and half a pixel more or less makes a larger difference)
    for (var k = 0; k < 9; k = k + 1) { let q = src(i32(g.x) + k % 3 - 1, i32(g.y) + k / 3 - 1); lo = min(lo, q); hi = max(hi, q); }
    let r = hi - lo; good[t.same + i] = max(d.x, max(d.y, d.z)) / (14.0 + 0.10 * max(r.x, max(r.y, r.z)));
}
@compute @workgroup_size(8, 8)
fn trust(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.w || g.y >= t.h) { return; }
    var s = 0.0; var n = 0.0;
    for (var j = -2; j <= 2; j = j + 1) { for (var i = -2; i <= 2; i = i + 1) {
        let k = select(1.0, 0.75, abs(i) == 2) * select(1.0, 0.75, abs(j) == 2);
        s = s + k * good[t.same + u32(clamp(i32(g.y) + j, 0, i32(t.h) - 1)) * t.w + u32(clamp(i32(g.x) + i, 0, i32(t.w) - 1))]; n = n + k;
    } }
    let v = flow[t.dense + g.y * t.w + g.x]; var apart = 0.0;   // (where two things that move differently meet, what was there does not tell what is there now)
    for (var k = 0; k < 9; k = k + 1) { apart = max(apart, length(flow[t.dense + u32(clamp(i32(g.y) + (k / 3 - 1) * 2, 0, i32(t.h) - 1)) * t.w + u32(clamp(i32(g.x) + (k % 3 - 1) * 2, 0, i32(t.w) - 1))] - v)); }
    let d = s / n; good[t.sure + g.y * t.w + g.x] = select(exp(-d * d) * (1.0 - smoothstep(0.6, 1.8, apart)), 0.0, t.first != 0u);
}
// twice as large: this picture between its pixels, and the history where it was
@compute @workgroup_size(8, 8)
fn gather(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.w * 2u || g.y >= t.h * 2u) { return; }
    let sx = i32(g.x >> 1u); let sy = i32(g.y >> 1u); let a = cubic(select(0.75, 0.25, (g.x & 1u) == 1u)); let b = cubic(select(0.75, 0.25, (g.y & 1u) == 1u));
    let bx = sx - select(2, 1, (g.x & 1u) == 1u); let by = sy - select(2, 1, (g.y & 1u) == 1u);
    var c = vec3<f32>(); var lo = vec3<f32>(255.0); var hi = vec3<f32>();
    for (var j = 0; j < 4; j = j + 1) { for (var i = 0; i < 4; i = i + 1) { let s = src(bx + i, by + j); c = c + s * a[i] * b[j]; if (abs(bx + i - sx) <= 1 && abs(by + j - sy) <= 1) { lo = min(lo, s); hi = max(hi, s); } } }
    let k = u32(sy) * t.w + u32(sx); let m = good[t.sure + k] * t.join; var v = c;
    if (m > 0.0) {
        let p = vec2<f32>(f32(g.x), f32(g.y)) + flow[t.dense + k] * 2.0; let f = floor(p); let u = cubic(p.x - f.x); let w = cubic(p.y - f.y); var h = vec3<f32>();
        for (var j = 0; j < 4; j = j + 1) { for (var i = 0; i < 4; i = i + 1) { h = h + old2(i32(f.x) - 1 + i, i32(f.y) - 1 + j) * u[i] * w[j]; } }
        v = mix(c, clamp(h, lo - 5.0, hi + 5.0), m);
    }
    both[t.gather_now + g.y * t.w * 2u + g.x] = vec2<u32>(pack2x16float(v.xy), pack2x16float(vec2<f32>(v.z, 0.0)));
}
// what the network gets: as large as the disc's picture again
@compute @workgroup_size(8, 8)
fn give(@builtin(global_invocation_id) g: vec3<u32>) {
    if (g.x >= t.iw || g.y >= t.ih) { return; }
    let x = u32(clamp(i32(g.x) - 8, 0, i32(t.w) - 1)) * 2u; let y = u32(clamp(i32(g.y) - 8, 0, i32(t.h) - 1)) * 2u; let i = t.gather_now + y * t.w * 2u + x; let r = t.w * 2u;
    let a = both[i]; let b = both[i + 1u]; let c = both[i + r]; let d = both[i + r + 1u];
    fine[g.y * t.iw + g.x] = word(vec3<f32>(unpack2x16float(a.x) + unpack2x16float(b.x) + unpack2x16float(c.x) + unpack2x16float(d.x), unpack2x16float(a.y).x + unpack2x16float(b.y).x + unpack2x16float(c.y).x + unpack2x16float(d.y).x) * 0.25);
}
fn made(x: i32, y: i32) -> vec3<f32> { return rgb(big[u32(clamp(y, 0, i32(t.h * t.n) - 1)) * t.w * t.n + u32(clamp(x, 0, i32(t.w * t.n) - 1))]); }
fn last(x: i32, y: i32) -> vec3<f32> { return rgb(shown[t.before + u32(clamp(y, 0, i32(t.h * t.n) - 1)) * t.w * t.n + u32(clamp(x, 0, i32(t.w * t.n) - 1))]); }
// and what the network made, with what it made of the picture before
@compute @workgroup_size(8, 8)
fn stay(@builtin(global_invocation_id) g: vec3<u32>) {
    let W = t.w * t.n;
    if (g.x >= W || g.y >= t.h * t.n) { return; }
    let c = made(i32(g.x), i32(g.y)); let k = (g.y / t.n) * t.w + g.x / t.n; let m = good[t.sure + k] * t.hold; var v = c;
    if (m > 0.0) {
        let p = vec2<f32>(f32(g.x), f32(g.y)) + flow[t.dense + k] * f32(t.n); let f = floor(p); let u = cubic(p.x - f.x); let w = cubic(p.y - f.y); var h = vec3<f32>();
        for (var j = 0; j < 4; j = j + 1) { for (var i = 0; i < 4; i = i + 1) { h = h + last(i32(f.x) - 1 + i, i32(f.y) - 1 + j) * u[i] * w[j]; } }
        var lo = c; var hi = c; let far = max(1, i32(t.n) - 1);
        for (var q = 0; q < 9; q = q + 1) { let s = made(i32(g.x) + (q % 3 - 1) * far, i32(g.y) + (q / 3 - 1) * far); lo = min(lo, s); hi = max(hi, s); }
        v = mix(c, clamp(h, lo - 6.0, hi + 6.0), m);
    }
    shown[t.after + g.y * W + g.x] = word(v);
}
)wgsl";
    }
    bool init() {
        if (program[stay]) return true;
        WGPUBindGroupLayoutEntry e[9];
        for (std::uint32_t i = 0; i < 9; ++i) e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, e[i].binding = i, e[i].visibility = WGPUShaderStage_Compute, e[i].buffer.type = i == 8 ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_Storage;
        e[8].buffer.hasDynamicOffset = true, e[8].buffer.minBindingSize = sizeof(T);
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 9, ld.entries = e, layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pd.bindGroupLayoutCount = 1, pd.bindGroupLayouts = &layout;
        WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(g_device, &pd);
        WGPUShaderModule module = module_of(text());
        static const char *const names[kPrograms] = {"paint", "apart", "together", "back", "half", "search", "calm", "spread", "fits", "trust", "gather", "give", "stay"};
        bool ok = module != nullptr;
        for (int k = 0; k < kPrograms && ok; ++k) ok = (program[k] = program_of(module, pl, names[k])) != nullptr;
        wgpuPipelineLayoutRelease(pl);
        if (module) wgpuShaderModuleRelease(module);
        if (!steps) steps = make_buffer(kMost * kStride, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        if (!ok || !steps) return program[stay] = nullptr, false;
        return true;
    }
    // pictures of nw x nh (each a multiple of 8), made `many` times as large; small: with the border, what came from the disc; big: what the network makes; out: the made pictures
    bool room(std::uint32_t nw, std::uint32_t nh, std::uint32_t many, WGPUBuffer small, WGPUBuffer big, WGPUBuffer out) {
        if (!init() || nw % 8 || nh % 8) return false;
        for (WGPUBuffer *b : {&grey, &flow, &good, &both, &fine}) if (*b) wgpuBufferRelease(*b), *b = nullptr;
        if (group) wgpuBindGroupRelease(group), group = nullptr;
        w = nw, h = nh, n = many, turn = 0;
        std::uint32_t one = 0, o = 0;
        for (int i = 0; i < 4; ++i) lw[i] = w >> i, lh[i] = h >> i, cw[i] = (lw[i] + 3) / 4, ch[i] = (lh[i] + 3) / 4, at[0][i] = one, one += lw[i] * lh[i];
        for (int k = 1; k < 4; ++k) for (int i = 0; i < 4; ++i) at[k][i] = at[0][i] + static_cast<std::uint32_t>(k) * one;   // (0, 1: this picture and the one before; 2, 3: the two halves of one with the lines of two moments)
        for (int i = 0; i < 4; ++i) cells[i] = o, o += cw[i] * ch[i], calmed[i] = o, o += cw[i] * ch[i];
        dense = o;
        const std::uint64_t all = static_cast<std::uint64_t>(w) * h;
        grey = make_buffer(static_cast<std::uint64_t>(one) * 16, WGPUBufferUsage_Storage), flow = make_buffer((o + all) * 8, WGPUBufferUsage_Storage), good = make_buffer((o + all * 2) * 4, WGPUBufferUsage_Storage);
        both = make_buffer(all * 4 * 2 * 8, WGPUBufferUsage_Storage), fine = make_buffer(static_cast<std::uint64_t>(w + 2 * kPad) * (h + 2 * kPad) * 4, WGPUBufferUsage_Storage);
        if (!grey || !flow || !good || !both || !fine) return false;
        const WGPUBuffer b[9] = {small, grey, flow, good, both, fine, big, out, steps};
        WGPUBindGroupEntry e[9];
        for (std::uint32_t i = 0; i < 9; ++i) e[i] = WGPU_BIND_GROUP_ENTRY_INIT, e[i].binding = i, e[i].buffer = b[i], e[i].size = i == 8 ? sizeof(T) : WGPU_WHOLE_SIZE;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = layout, d.entryCount = 9, d.entries = e;
        return (group = wgpuDeviceCreateBindGroup(g_device, &d)) != nullptr;
    }
    // the picture in `small`: what has to be done for it. mixed: it has the lines of two moments; before, after: where in `out` the last one is, and where this one goes
    void begin(bool first, bool mixed, std::uint32_t before, std::uint32_t after) {
        todo.clear(), numbers.assign(kMost * kStride, 0);
        const std::uint32_t twice = w * 2 * h * 2, c = static_cast<std::uint32_t>(turn);
        const auto numbers_of = [&](int i, int now, int old) {   // size i of the grey `now`, looked for in the grey `old`
            T t{};
            t.w = w, t.h = h, t.iw = w + 2 * kPad, t.ih = h + 2 * kPad, t.n = n, t.first = first ? 1u : 0u, t.before = before, t.after = after;
            t.lw = lw[i], t.lh = lh[i], t.now = at[now][i], t.old = at[old][i], t.cw = cw[i], t.ch = ch[i], t.cells = cells[i], t.calmed = calmed[i], t.coarse = 0xFFFFFFFFu;
            if (i < 3) t.coarse = calmed[i + 1], t.ccw = cw[i + 1], t.cch = ch[i + 1];
            if (i > 0) t.finer = at[now][i - 1];
            t.gather_now = c * twice, t.gather_old = (1 - c) * twice, t.dense = dense, t.same = dense, t.sure = dense + w * h, t.join = 0.92f, t.hold = 0.88f;
            return t;
        };
        const auto add = [&](int what, const T &t, std::uint32_t x, std::uint32_t y) {
            std::memcpy(numbers.data() + todo.size() * kStride, &t, sizeof t);
            todo.push_back({what, x, y});
        };
        const auto look = [&](int now, int old) {   // from the smallest size on
            for (int i = 3; i >= 0; --i) { const T t = numbers_of(i, now, old); add(search, t, cw[i], ch[i]), add(calm, t, cw[i], ch[i]); }
        };
        if (mixed) {
            const T t = numbers_of(0, 2, 3);
            add(apart, t, w, h);
            for (int k = 2; k < 4; ++k) for (int i = 1; i < 4; ++i) add(half, numbers_of(i, k, k), lw[i], lh[i]);
            look(2, 3);
            add(spread, t, w, h), add(together, t, t.iw, t.ih), add(back, t, t.iw, t.ih);
        }
        const int now = turn, old = 1 - turn;
        const T t = numbers_of(0, now, old);
        add(paint, t, w, h);
        for (int i = 1; i < 4; ++i) add(half, numbers_of(i, now, old), lw[i], lh[i]);
        look(now, old);
        add(spread, t, w, h), add(fits, t, w, h), add(trust, t, w, h), add(gather, t, w * 2, h * 2), add(give, t, t.iw, t.ih);
        add(stay, t, w * n, h * n);
        wgpuQueueWriteBuffer(g_queue, steps, 0, numbers.data(), todo.size() * kStride);
    }
    void encode(WGPUCommandEncoder enc, std::size_t from, std::size_t to) const {
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
        for (std::size_t k = from; k < to; ++k) {
            const std::uint32_t offset = static_cast<std::uint32_t>(k) * kStride;
            wgpuComputePassEncoderSetPipeline(pass, program[todo[k].program]);
            wgpuComputePassEncoderSetBindGroup(pass, 0, group, 1, &offset);
            wgpuComputePassEncoderDispatchWorkgroups(pass, (todo[k].x + 7) / 8, (todo[k].y + 7) / 8, 1);
        }
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    void before_net(WGPUCommandEncoder enc) const { encode(enc, 0, todo.size() - 1); }
    void after_net(WGPUCommandEncoder enc) { encode(enc, todo.size() - 1, todo.size()), turn = 1 - turn; }
} follow;

bool programs() {
    if (put) return true;
    WGPUBindGroupLayoutEntry e[5];
    for (std::uint32_t i = 0; i < 5; ++i) e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, e[i].binding = i, e[i].visibility = WGPUShaderStage_Compute, e[i].buffer.type = i == 4 ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_Storage;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 5, ld.entries = e;
    layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pd.bindGroupLayoutCount = 1, pd.bindGroupLayouts = &layout;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(g_device, &pd);
    WGPUShaderModule module = module_of(text());
    take = program_of(module, pl, "take"), lay = program_of(module, pl, "lay"), put = program_of(module, pl, "put");
    wgpuPipelineLayoutRelease(pl);
    if (module) wgpuShaderModuleRelease(module);
    words = make_buffer(sizeof plan.words, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst), words2 = make_buffer(sizeof plan.words, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    return take && lay && put && words && words2 && follow.init();
}

struct Job { bool on = false, begun = false; int slot = 0; std::uint64_t id = 0; } job;   // the picture being made
void forget() {   // another film, or nothing on the screen of the one before
    for (Slot &q : slots) q = Slot{};
    serial += 10, combs_n = 0, newest = -1, on_screen = 0, due = 0, job.on = false;
    last_frame += kFrames, first_frame = last_frame + 1, five.begin(-1), apart_now = true;
}
bool room(std::uint32_t nw, std::uint32_t nh) {
    if (!programs()) return false;
    if (nw != w || nh != h) {
        for (WGPUBuffer *b : {&pics, &small, &big, &shown}) if (*b) wgpuBufferRelease(*b), *b = nullptr;
        w = h = 0, scratch_of = nullptr, forget();
        for (Pic &q : ring) q = Pic{};
        const std::uint64_t one = static_cast<std::uint64_t>(nw) * nh * 4, l = one * times * times;
        const std::uint64_t table = static_cast<std::uint64_t>((nw + kPartSide - 1) / kPartSide) * ((nh + kPartSide - 1) / kPartSide) * 4;   // (shares)
        pics = make_buffer(one * kPics + table, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst), small = make_buffer(static_cast<std::uint64_t>(nw + 2 * kPad) * (nh + 2 * kPad) * 4, WGPUBufferUsage_Storage);
        big = make_buffer(by_files ? 16 : l, WGPUBufferUsage_Storage), shown = make_buffer(l * kSlots, WGPUBufferUsage_Storage);
        if (!pics || !small || !big || !shown || (!by_files && !follow.room(nw, nh, times, small, big, shown))) return false;
        if (times == 2 && !little.room(nw + 2 * kPad, nh + 2 * kPad, nw, follow.fine, big)) return false;
        w = nw, h = nh;
        std::fprintf(stderr, "[gpu] films: %ux%u, %s\n", w, h, by_files ? "made beforehand, four times as large" : times == 4 ? "made four times as large" : "made twice as large");
    }
    if (scratch_of != g_scratch || !group) {
        if (group) wgpuBindGroupRelease(group), wgpuBindGroupRelease(group2);
        const WGPUBuffer b[5] = {g_scratch, pics, small, shown, words};
        WGPUBindGroupEntry e[5];
        for (std::uint32_t i = 0; i < 5; ++i) e[i] = WGPU_BIND_GROUP_ENTRY_INIT, e[i].binding = i, e[i].buffer = b[i], e[i].size = i == 4 ? sizeof plan.words : WGPU_WHOLE_SIZE;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = layout, d.entryCount = 5, d.entries = e;
        group = wgpuDeviceCreateBindGroup(g_device, &d), e[4].buffer = words2, group2 = wgpuDeviceCreateBindGroup(g_device, &d), scratch_of = g_scratch;
    }
    return group && group2;
}

// Pixels the processor sends to a place where a picture that is shown may be (queue_upload)
void note(const Image &im, const std::uint8_t *bytes, std::uint32_t pixels, std::uint32_t lead) {
    if (!level || lead || im.bpp < 16 || im.dbw < 8 || im.dbp % 32 || !im.rrw || im.dsax + im.rrw > kSentW) return;
    Sent *to = nullptr;
    for (Sent &q : sent) if (q.dbp == im.dbp && q.dbw == im.dbw) to = &q;
    if (!to) {
        to = &sent[0];
        for (Sent &q : sent) if (q.used < to->used) to = &q;
        to->dbp = im.dbp, to->dbw = im.dbw, to->rows = im.bpp == 16 ? 64 : 32, to->green.assign(kSentW * kSentH, 0);
    }
    to->used = ++sent_uses;
    if (static int told = 0; im.done == 0 && told < 60) {
        static const bool tell = os::env("PS2_FILM_LOG") == "1";
        static std::uint64_t seen[60] = {};
        const std::uint64_t what = static_cast<std::uint64_t>(im.dbp) << 40 | static_cast<std::uint64_t>(im.dbw) << 32 | im.dpsm << 24 | im.rrw << 12 | im.total / im.rrw;
        if (tell && std::find(seen, seen + told, what) == seen + told)
            seen[told++] = what, std::fprintf(stderr, "[film] sent to %X, %u wide, format %X: %u x %u at %u, %u\n", im.dbp, im.dbw * 64, im.dpsm, im.rrw, im.total / im.rrw, im.dsax, im.dsay);
    }
    std::uint32_t x = im.done % im.rrw, y = im.dsay + im.done / im.rrw;
    for (std::uint32_t i = 0; i < pixels && y < kSentH;) {
        const std::uint32_t n = std::min(pixels - i, im.rrw - x);
        std::uint8_t *d = to->green.data() + static_cast<std::size_t>(y) * kSentW + im.dsax + x;
        if (im.bpp == 32) for (std::uint32_t k = 0; k < n; ++k) d[k] = bytes[(i + k) * 4 + 1];
        else if (im.bpp == 24) for (std::uint32_t k = 0; k < n; ++k) d[k] = bytes[(i + k) * 3 + 1];
        else for (std::uint32_t k = 0; k < n; ++k) d[k] = static_cast<std::uint8_t>(((bytes[(i + k) * 2] >> 5) | (bytes[(i + k) * 2 + 1] << 3)) << 3);
        i += n, x = 0, ++y;
    }
}

// Combs, counted where something moves between a (before) and b
void measure(const std::uint8_t *a, const std::uint8_t *b, Pic &n) {
    const int W = static_cast<int>(w), across = (W + kPartSide - 1) / kPartSide;
    n.parts.assign(static_cast<std::size_t>(across) * ((h + kPartSide - 1) / kPartSide), Pic::Part{});
    n.moved = n.own = n.field = n.woven = 0;
    for (int y = 2; y + 2 < static_cast<int>(h); ++y) {
        const std::uint8_t *a1 = a + (y - 1) * W, *a2 = a1 + W, *a3 = a2 + W, *b0 = b + (y - 2) * W, *b1 = b0 + W, *b2 = b1 + W, *b3 = b2 + W, *b4 = b3 + W;
        const std::uint8_t *mid_ = (y & 1) ? b2 : a2, *up = (y & 1) ? a1 : b1, *down = (y & 1) ? a3 : b3;   // (its odd lines, the even ones of the one before)
        Pic::Part *part = n.parts.data() + static_cast<std::size_t>(y / kPartSide) * across;
        for (int from = 0; from < W; from += kPartSide, ++part) {
            int c0 = 0, c1 = 0, c2 = 0, c3 = 0;
            for (int x = from, to = std::min(W, from + kPartSide); x < to; ++x) {
                const int m = (std::abs(a1[x] - b1[x]) > 8) | (std::abs(a2[x] - b2[x]) > 8) | (std::abs(a3[x] - b3[x]) > 8);
                c0 += m;
                c1 += m & ((b1[x] - b2[x]) * (b3[x] - b2[x]) > 144);
                c2 += m & ((b0[x] - b2[x]) * (b4[x] - b2[x]) > 144);
                c3 += m & ((up[x] - mid_[x]) * (down[x] - mid_[x]) > 144);
            }
            n.moved += c0, part->own += c1, part->field += c2, part->woven += c3;
        }
    }
    for (const Pic::Part &q : n.parts) n.own += q.own, n.field += q.field, n.woven += q.woven;
}
// For lay: how much of every square is put together from the lines that belong together (1) or left as the disc has it (0). All of it in a picture whose halves are of two moments for all to see: what
// has no comb there may still be of the other moment.
void shares(const Pic &n, bool woven) {
    const int across = static_cast<int>((w + kPartSide - 1) / kPartSide), down = static_cast<int>((h + kPartSide - 1) / kPartSide);
    static std::vector<float> table, alone;
    table.assign(static_cast<std::size_t>(across) * down, 1.0f);
    const auto rise = [](float from, float to, float v) { const float t = std::clamp((v - from) / (to - from), 0.0f, 1.0f); return t * t * (3 - 2 * t); };
    const float all = rise(1.2f, 1.8f, (static_cast<float>(n.own) + 60.0f) / (static_cast<float>(n.field) + 150.0f));
    if (n.parts.size() == table.size() && all < 1) {
        alone = table;
        for (int j = 0; j < down; ++j) for (int i = 0; i < across; ++i) {
            float own = 0, field = 0, wove = 0;   // (with the squares around it)
            for (int v = -1; v <= 1; ++v) for (int u = -1; u <= 1; ++u) {
                const Pic::Part &q = n.parts[static_cast<std::size_t>(std::clamp(j + v, 0, down - 1)) * across + std::clamp(i + u, 0, across - 1)];
                const float k = (u ? 0.5f : 1.0f) * (v ? 0.5f : 1.0f);
                own += static_cast<float>(q.own) * k, field += static_cast<float>(q.field) * k, wove += static_cast<float>(q.woven) * k;
            }
            const float comb = (own + 3) / (field + 8);
            alone[static_cast<std::size_t>(j) * across + i] = std::max(all, woven ? rise(-0.1f, 0.2f, (own - wove) / (own + wove + 12)) * rise(0.7f, 1.0f, comb) : rise(1.0f, 1.5f, comb));
        }
        for (int j = 0; j < down; ++j) for (int i = 0; i < across; ++i) {   // (what moves fast takes the squares beside it along: its edge is in them, too)
            float &most = table[static_cast<std::size_t>(j) * across + i];
            most = 0;
            for (int v = std::max(0, j - 1); v <= std::min(down - 1, j + 1); ++v) for (int u = std::max(0, i - 1); u <= std::min(across - 1, i + 1); ++u) most = std::max(most, alone[static_cast<std::size_t>(v) * across + u]);
        }
    }
    wgpuQueueWriteBuffer(g_queue, pics, static_cast<std::uint64_t>(w) * h * 4 * kPics, table.data(), table.size() * 4);
}

Pic *find(std::uint64_t n) { Pic &q = ring[n % kPics]; return n && q.serial == n ? &q : nullptr; }
Frame *frame(std::uint64_t n) { Frame &q = frames[n % kFrames]; return n && q.id == n ? &q : nullptr; }
// its lines are all here
bool can(const Frame &f) {
    const Pic *p = find(f.pic), *b = f.lines == Frame::woven ? find(f.pic - 1) : p;
    return p && p->taken && b && b->taken;
}
Frame &add(const Pic &n, double at, decltype(Frame::lines) lines) {
    const Frame *before = last_frame >= first_frame ? frame(last_frame) : nullptr;
    Frame &f = frames[++last_frame % kFrames];
    f.id = last_frame, f.pic = n.serial, f.lines = lines, f.number = n.number, f.at = before ? std::max(at, before->at + 0.5) : at;
    return f;
}

// A picture of a film came on at vblank `at`
Pic &arrived(const DisplaySource &src, double at) {
    Pic *before = find(serial);
    if (before && at - before->at > 12) forget(), before = nullptr;
    six_of_five = !by_files && told_five < 0 && (times == 2 || net_ms + kFollowMs < 24);
    static std::uint32_t film_seen = 0;
    if (const std::uint32_t film = ps2::iop::kernel::film_serial(); !before) five.begin(told_five >= 0 ? told_five : film != film_seen ? 0 : -1), film_seen = film;   // (its first picture, or the first one after a state was loaded in the middle of it)
    else five.next();
    Pic &n = ring[++serial % kPics];
    n.serial = serial, n.at = at, n.moved = n.own = n.field = n.woven = 0, n.mixed = n.taken = false, n.number = -1;
    n.green.clear(), n.parts.clear();
    const Sent *from = nullptr;
    std::uint32_t down = 0;   // (both buffers may be sent as places of one large one: some rows of pages further down)
    for (const Sent &q : sent)
        if (q.dbw && q.dbw == src.fbw && src.fbp >= q.dbp && (src.fbp - q.dbp) / 32 % q.dbw == 0 && (!from || q.used > from->used)) {
            const std::uint32_t d = (src.fbp - q.dbp) / 32 / q.dbw * q.rows + src.dby;
            if (src.dbx + w <= kSentW && d + h <= kSentH) from = &q, down = d;
        }
    if (from) {
        n.green.resize(static_cast<std::size_t>(w) * h);
        for (std::uint32_t y = 0; y < h; ++y) std::memcpy(n.green.data() + static_cast<std::size_t>(y) * w, from->green.data() + static_cast<std::size_t>(y + down) * kSentW + src.dbx, w);
    }
    n.number = by_files ? kept::number(n.green) : -1;
    // The lines of two moments? A comb where something moves; how much of one there is without that depends on what the picture shows, so it is held against the least combed of the last five
    // (two or three out of every five are whole).
    float comb = 0, least = 0;
    if (before && !before->green.empty() && !n.green.empty()) {
        measure(before->green.data(), n.green.data(), n);
        comb = (static_cast<float>(n.own) + 60.0f) / (static_cast<float>(n.field) + 150.0f);
        if (n.moved > static_cast<int>(w * h / 4 * 3)) combs_n = 0;   // (another scene)
        if (combs_n == 5) std::copy(combs + 1, combs + 5, combs), --combs_n;
        combs[combs_n++] = comb;
        float a = 1e9f, b = 1e9f;
        for (int k = 0; k < combs_n; ++k) if (combs[k] < a) b = a, a = combs[k]; else b = std::min(b, combs[k]);
        least = combs_n > 2 ? (a + b) / 2 : 0;
        n.mixed = comb > 0.75f || (combs_n > 2 ? comb > 1.12f * least + 0.02f && comb > 0.25f : comb > 0.6f);
    } else {
        combs_n = 0;
    }
    five.see(n, static_cast<float>(w * h));
    // the film's pictures that are in it (or end in it)
    if (by_files) add(n, at, Frame::whole);
    else if (five.now < 0 || five.now > 4) add(n, at, n.mixed ? Frame::two : Frame::whole);
    else {
        const int r = five.now;
        if (r >= 2 && n.moved > static_cast<int>(w * h / 100)) apart_now = comb > (apart_now ? 1.0f : 1.3f);
        const bool six = six_of_five && apart_now;
        const double from = at - 2 * r, step = 5.0 / 3.0;   // (where this five began; a picture of the film lasts five thirds of a vblank)
        const auto time = [&](int k) { return six ? from + step * k : at; };
        const float wove = (static_cast<float>(n.woven) + 60.0f) / (static_cast<float>(n.field) + 150.0f);
        // One half alone is always of one moment: so is the third of the five, and what does not look as it should (a cut in the middle of a five, or a film that has just left them).
        if (r == 2 || (n.mixed && comb > 1.3f && (r < 2 || wove > comb * 0.9f))) add(n, time(r), Frame::odd);
        else if (r < 2) add(n, time(r), Frame::whole);
        else {
            add(n, time(r), before ? Frame::woven : Frame::odd);
            if (r == 4 && six) add(n, time(5), Frame::even);
        }
    }
    if (tells()) std::fprintf(stderr, "[film] picture %llu at %.0f, %d of a five (%.1f %.1f %.1f %.1f %.1f, %.1f), up to %llu: comb %.2f, the least of the last ones %.2f%s%s\n", static_cast<unsigned long long>(serial), at, five.now, five.of[0], five.of[1], five.of[2], five.of[3], five.of[4], five.of[5], static_cast<unsigned long long>(last_frame), comb, least, n.mixed ? ": of two moments" : "", n.green.empty() ? " (not seen)" : by_files ? n.number < 0 ? " (not one of the film's)" : (", number " + std::to_string(n.number)).c_str() : "");
    if (tells() && n.green.empty() && n.serial % 50 < 2) std::fprintf(stderr, "[film] shown from %X, %u wide, %u x %u at %u, %u\n", src.fbp, src.fbw * 64, w, h, src.dbx, src.dby);
    return n;
}

bool film_picture(const DisplaySource &src, std::uint64_t &newest) {
    if (!level || src.halved || src.overlay.active || src.width < 64 || src.height < 64) return false;
    const std::uint64_t now = g_seen_frame.load(std::memory_order_relaxed) + 1;
    const Range r = pages(src.fbp, src.fbw, src.psm, static_cast<int>(src.dbx), static_cast<int>(src.dby), static_cast<int>(src.dbx + src.width) - 1, static_cast<int>(src.dby + src.height) - 1);
    std::uint32_t all = 0, now_sent = 0;
    for (std::uint64_t q = r.lo; q < r.hi; q += 8192) {
        const std::uint64_t f = g_upload_frame[(q >> 13) & 511u];
        ++all, newest = std::max(newest, f);
        if (f && f + 6 >= now) ++now_sent;
    }
    return all && now_sent * 10 >= all * 9;
}
std::uint32_t where(const Pic *q) { return static_cast<std::uint32_t>(q->serial % kPics) * w * h; }
std::uint32_t place(int slot) { return static_cast<std::uint32_t>(slot) * w * h * times * times; }
void fill(std::uint32_t *to, std::uint32_t at) {
    const std::uint32_t v[12] = {w, h, static_cast<std::uint32_t>(g_scale), at, 0, 0, 0, 0, w + 2 * kPad, h + 2 * kPad, 0, 0};
    std::memcpy(to, v, sizeof v);
}
// Whether a picture that the processor put on the screen is a film's: one of the size there is room for, or the third of another size in a row. (The game also puts single pictures there, as
// the last one of a room it leaves.)
bool one_of_many(const DisplaySource &src, std::uint64_t newest_up) {
    if (w == src.width && h == src.height) return true;
    static std::uint64_t key = 0, at = 0;
    static int n = 0;
    const std::uint64_t now = g_seen_frame.load(std::memory_order_relaxed), k = mix64(newest_up, static_cast<std::uint64_t>(src.fbp) << 32 | src.width << 16 | src.height);
    if (k != key) n = now <= at + 4 ? n + 1 : 1, key = k, at = now;
    return n > 2;
}
// Whether the film that plays is one that was made beforehand
void choose() {
    kept::look();
    const bool files = kept::on() && kept::there();
    if (files == by_files) return;
    if (files) own_times = times, times = kept::kTimes;
    else times = own_times;
    by_files = files, w = h = 0;   // (other buffers)
}
// The picture that has just come on (60 pictures a second: on_picture, before what was drawn is submitted): into `pics` right away
void capture(const DisplaySource &src, double at) {
    std::uint64_t newest_up = 0;
    if (level) choose();
    if (!times || g_scale < 2 || !film_picture(src, newest_up) || !one_of_many(src, newest_up) || !room(src.width, src.height)) return;
    Pic &n = arrived(src, at);
    const std::uint32_t to = field_base(g_field), param = display_params(src, to);
    g_param_records[param][19] = 0;
    push_display(src, to, param);
    plan = Plan{}, plan.take = true, fill(plan.words, to), plan.words[4] = where(&n), n.taken = true;
}
bool pending() {   // the picture on the screen is a film's, and what comes next is not the same again
    const Pic *n = level && times && w ? find(serial) : nullptr;
    return n && static_cast<double>(g_seen_frame.load(std::memory_order_relaxed)) - n->at <= kLate + 1;
}

// The work for a picture is cut into pieces: following it, the network's layers, and what stays
std::uint32_t before_net() { return times == 4 ? 4u : 1u; }
std::uint32_t pieces() { return times == 4 ? net.pieces() + before_net() + 1 : 2u; }
bool start() {   // the next picture (nothing is recorded yet); false: there is none, or no place for it
    const std::uint64_t id = std::max(due, newest >= 0 ? slots[newest].id + 1 : 0);
    const Frame *f = frame(id);
    if (!f || !can(*f)) return false;
    int to = -1;
    for (int k = 0; k < static_cast<int>(kSlots); ++k) {
        const Slot &q = slots[k];
        if (k == newest || (q.id && q.id == on_screen) || (q.ready && q.id >= due)) continue;   // (the next one follows it; it is on the screen; it is still to come)
        if (to < 0 || q.id < slots[to].id) to = k;
    }
    if (to < 0) return false;
    slots[to] = Slot{id, false}, job = Job{true, false, to, id};
    return true;
}
bool work(WGPUCommandEncoder enc, int &room_for) {   // records the next pieces of the picture under way; true when it is whole
    if (!job.begun) {
        const Frame *f = frame(job.id);
        if (!f || !can(*f)) { slots[job.slot] = Slot{}, job.on = false; return false; }
        std::uint32_t v[12];
        const Pic *b = find(f->pic - 1);
        fill(v, 0), v[4] = where(find(f->pic)), v[5] = w * h * kPics, v[10] = b && b->taken ? where(b) : v[4], v[11] = f->lines == Frame::two ? 0u : static_cast<std::uint32_t>(f->lines);
        if (v[11]) shares(*find(f->pic), f->lines == Frame::woven);
        wgpuQueueWriteBuffer(g_queue, words2, 0, v, sizeof v);
        follow.begin(newest < 0, f->lines == Frame::two, place(std::max(0, newest)), place(job.slot));
        run_on(enc, group2, lay, w + 2 * kPad, h + 2 * kPad);
        follow.before_net(enc);
        if (times == 4) {
            hdgpu::Place out;
            out.buffer = big, out.pitch = w * 4, out.left = out.top = kPad * 4, out.width = w * 4, out.height = h * 4;
            if (!net.begin(follow.fine, 0, w + 2 * kPad, h + 2 * kPad, out)) { slots[job.slot] = Slot{}, job.on = false, times = 0, w = h = 0; return false; }
        }
        job.begun = true, room_for -= static_cast<int>(before_net());
        if (room_for <= 0) return false;
    }
    if (times == 4) {
        const std::uint32_t left = net.left();
        const bool all = net.encode(enc, static_cast<std::uint32_t>(room_for));
        room_for -= static_cast<int>(left - net.left());
        if (!all) return false;
    } else {
        little.encode(enc);
    }
    follow.after_net(enc), --room_for;
    slots[job.slot].ready = true, newest = job.slot, job.on = false, ++made;
    if (g_pcsx_log && made % 300 == 0) std::fprintf(stderr, "[gpu] films: %llu pictures made\n", static_cast<unsigned long long>(made));
    return true;
}
// (a film made beforehand) The next pictures: each only has to be put on the card
void fetch() {
    static std::vector<std::uint8_t> bytes;
    for (int k = 0; k < 2; ++k) {
        if (!job.on && !start()) return;
        const Frame *f = frame(job.id);
        if ((f ? kept::take(f->number, bytes) : -1) <= 0 || !kept::colours.room(w * times, h * times, shown)) { slots[job.slot] = Slot{}, job.on = false; return; }   // (asked for again at the next refresh)
        wgpuQueueWriteBuffer(g_queue, kept::colours.nv, 0, bytes.data(), bytes.size());
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        kept::colours.run(enc, true, w * times, h * times, place(job.slot));
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd), wgpuCommandEncoderRelease(enc);
        slots[job.slot].ready = true, newest = job.slot, job.on = false, ++made;
    }
}
double vblanks() { return ps2::refresh_rate() > 55 ? 59.94 : 50.0; }
bool busy() { return level && times && w && group2 && g_scale > 1 && g_seen_frame.load(std::memory_order_relaxed) <= showing + 1; }
// After a picture has gone to the screen: a part of the ones that come next
void ahead() {
    if (!busy()) return;
    static const bool off = os::env("PS2_FILM_AHEAD") == "0";
    if (off) return;
    if (by_files) { fetch(); return; }
    // The film has a new picture every other vblank, or six in ten. Until the first one of it is ready they get most of the time there is.
    const double hz = mid::g_hz > 0 ? mid::g_hz : vblanks();
    int room_for = static_cast<int>(std::ceil(pieces() * vblanks() * (six_of_five ? 0.6 : 0.5) / hz)) + (times == 4 ? 2 : 0);
    if (newest < 0) room_for = times == 4 ? std::max(room_for, static_cast<int>(750 / hz / std::max(0.05, net_ms / net.pieces()))) : 2;
    for (int k = 0; k < 3 && room_for > 0; ++k) {
        if (!job.on && !start()) return;
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        const bool whole = work(enc, room_for);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd), wgpuCommandEncoderRelease(enc);
        if (!whole) return;
    }
}
bool dry_run() {   // a picture of nothing through all of it
    Pic &n = ring[++serial % kPics];
    n.serial = serial, n.taken = n.mixed = true, due = add(n, 0, Frame::two).id;
    if (!start()) return false;
    int much = 1000;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    const bool whole = work(enc, much);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd), wgpuCommandEncoderRelease(enc);
    on_screen = due;
    return whole;
}
// When there is no film on the screen. One has begun on the disc (some 40 vblanks before its first picture, with nothing on the screen but black): everything it needs is made ready now, and
// not when the picture is there. And some time after the last one: the network's big buffers go.
void rest() {
    static std::uint32_t begun = ps2::iop::kernel::film_serial();
    static bool prepare = false;
    const std::uint64_t now = g_seen_frame.load(std::memory_order_relaxed);
    if (!level) return;
    kept::look();
    if (const std::uint32_t s = ps2::iop::kernel::film_serial(); s != begun) begun = s, prepare = g_scale > 1;
    if (prepare) {
        if (kept::on() && kept::looking()) return;   // (some milliseconds: whether it is kept on the disk)
        prepare = false, choose();
        if (!times) return;
        post::drain();
        if (room(640, 416) && (by_files ? kept::colours.room(w * times, h * times, shown) : dry_run())) forget(), showing = now;
        for (Pic &q : ring) q = Pic{};
    } else if (times == 4 && w && net.bytes() && now > showing + 1500) {
        job.on = false, net.rest();
    }
}
// The film's pictures may not hold the game up. The card was measured at the start, and the best it has ever done is what counts (card_best): busy with another program, hot, or in a
// laptop on its battery it can be two or three times slower, and the film went on in slow motion with its sound in pieces (25/12: two games at once, 36 of the 50 vblanks a second).
// True: two seconds in a row below the game's speed with the network at work.
bool falls_behind() {
    static std::chrono::steady_clock::time_point since{}, moved{};
    static std::uint64_t from = 0, at = 0;
    static int slow = 0;
    const auto now = std::chrono::steady_clock::now();
    const auto seconds = [now](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(now - t).count(); };
    const std::uint64_t v = g_seen_frame.load(std::memory_order_relaxed);
    const bool held = seconds(moved) > 0.5;   // (no new vblank for half a second: a menu, the window dragged)
    if (v != at) at = v, moved = now;
    const double took = seconds(since);
    if (held || took > 2 || v < from || v > showing + 5) { since = now, from = v, slow = 0; return false; }   // (or a film begins)
    if (took < 1) return false;
    const double rate = static_cast<double>(v - from) / took, whole_ = ps2::refresh_rate() > 55 ? 59.94 : 50.0;
    since = now, from = v;
    static const bool tire = !os::env("PS2_FILM_TIRE").empty();   // (tests: as if the card did not keep up)
    if (rate >= whole_ * 0.97 && !tire) { slow = 0; return false; }
    if (++slow < 2) return false;
    slow = 0;
    std::fprintf(stderr, "[gpu] films: the game ran at %.1f of its %.0f vblanks a second in this one: ", rate, whole_);
    return true;
}
// The picture about to be shown is one of a film, all of it: what was made of it takes its place (encode), and the display program leaves it as it is
bool consider(const DisplaySource &src, std::uint32_t at) {
    plan.run = plan.take = false;
    std::uint64_t newest_up = 0;
    if (level) choose();
    if (!times || g_scale < 2 || !film_picture(src, newest_up) || !one_of_many(src, newest_up)) return false;
    if (by_time && !by_files && falls_behind()) {
        times = times == 4 && little.init() ? 2 : 0, stepped_down = true, w = h = 0;
        std::fprintf(stderr, "%s from here on\n", times ? "made twice as large" : "as large as they are");
        if (!times) return false;
    }
    if (times == 2 && by_time && !by_files && !stepped_down && net.ready() && g_chip_ms * 0.29 + kFollowMs < 28 && g_seen_frame.load(std::memory_order_relaxed) > showing + 100) times = 4, net_ms = g_chip_ms * 0.29, w = h = 0;   // (another film, and the card was busy when it was measured: chip_learn)
    if (!room(src.width, src.height)) { std::fprintf(stderr, "[gpu] films: no room for them in HD\n"), times = 0; return false; }
    const double now = static_cast<double>(g_seen_frame.load(std::memory_order_relaxed));
    const std::uint64_t key = mix64(newest_up, src.fbp) | 1;
    Pic *n = nullptr;
    if (mid::g_in_tick) { for (Pic &q : ring) if (q.serial && q.at == show_at) n = &q; if (!n) return false; }
    else n = find(serial), key_seen = n && n->at >= now ? key : key_seen;
    fill(plan.words, at);
    if (!mid::g_in_tick && (key != key_seen || !n)) {
        n = &arrived(src, now), key_seen = key;
        plan.take = true, plan.words[4] = where(n), n->taken = true;
    }
    // which one belongs on the screen (60 pictures a second: they are 0.9 vblanks behind the game already)
    // (at 60 a second each of the film's pictures is there for two refreshes, and where one of them begins must not lie on the moment of a refresh: it would be one, then three)
    static double lean = 0;
    const double time = (mid::g_in_tick ? show_v + 0.9 + lean : now) - kLate;
    due = first_frame;
    for (const Frame &f : frames) if (f.id >= first_frame && f.at <= time + 0.01) due = std::max(due, f.id);
    if (const Frame *f = frame(due); mid::g_in_tick && mid::g_hz > 0 && f && six_of_five) {
        const double part = std::fmod(std::max(0.0, time - f->at) * mid::g_hz / vblanks(), 1.0);
        lean = std::clamp(lean + (part < 0.2 ? 0.01 : part > 0.8 ? -0.01 : 0.0), -0.5, 0.5);
    }
    const auto best = [&] { const Slot *s = nullptr; for (const Slot &q : slots) if (q.ready && q.id <= due && (!s || q.id > s->id)) s = &q; return s; };
    const Slot *s = best();
    if (by_files && (!s || s->id < due)) post::drain(), fetch(), s = best();
    if (s) {
        plan.words[6] = times, plan.words[7] = place(static_cast<int>(s - slots));
    } else {
        const Pic *d = nullptr;
        for (std::uint64_t k = due; k <= last_frame && !d; ++k) if (const Frame *f = frame(k)) if (const Pic *q = find(f->pic); q && q->taken) d = q;
        if (!d) return plan.take;
        plan.words[5] = where(d);
    }
    plan.run = true, showing = static_cast<std::uint64_t>(now), on_screen = s ? s->id : 0;
    if (tells()) std::fprintf(stderr, "[film] shown at %.2f: picture %llu, due %llu%s\n", mid::g_in_tick ? show_v : now, static_cast<unsigned long long>(s ? s->id : 0), static_cast<unsigned long long>(due), !s ? ": as the disc has it" : s->id < due ? ": late" : "");
    return true;
}

// (tests, PS2_FILM_LOG=1: when the card began and finished what a refresh of a film needs, and how long after the last one its picture was ready)
struct Clock {
    static constexpr std::uint32_t kSlots = 512;
    WGPUQuerySet set = nullptr;
    WGPUBuffer out = nullptr, read = nullptr;
    std::uint32_t n = 0;
    struct Of { double v; bool fresh, late; } of[kSlots] = {};
    int state = 0;   // 0 filling, 1 to be read, 2 on its way
    bool on() {
        static const bool want = os::env("PS2_FILM_LOG") == "1" && wgpuDeviceHasFeature(g_device, WGPUFeatureName_TimestampQuery);
        if (!want) return false;
        if (!set) {
            WGPUQuerySetDescriptor d = WGPU_QUERY_SET_DESCRIPTOR_INIT;
            d.type = WGPUQueryType_Timestamp, d.count = kSlots * 2, set = wgpuDeviceCreateQuerySet(g_device, &d);
            out = make_buffer(kSlots * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc), read = make_buffer(kSlots * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        if (state == 1) {
            state = 2;
            WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
            cb.mode = WGPUCallbackMode_AllowProcessEvents, cb.userdata1 = this;
            cb.callback = [](WGPUMapAsyncStatus st, WGPUStringView, void *self, void *) { if (st == WGPUMapAsyncStatus_Success) static_cast<Clock *>(self)->tell(); };
            wgpuBufferMapAsync(read, WGPUMapMode_Read, 0, kSlots * 16, cb);
        }
        if (state == 2) wgpuInstanceProcessEvents(g_instance);
        return state == 0 && n < kSlots;
    }
    void tell() {
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(read, 0, kSlots * 16));
        const double ms = g_ts_ns_per_tick / 1e6;
        double last = 0;
        for (std::uint32_t i = 0; t && i < kSlots; ++i) {
            const double a = static_cast<double>(t[i * 2] - t[0]) * ms, b = static_cast<double>(t[i * 2 + 1] - t[0]) * ms;
            std::fprintf(stderr, "[film-time] %.2f %s%s: put on the screen's picture from %.1f to %.1f ms; %.1f ms after the last new one\n", of[i].v, of[i].fresh ? "new" : "same", of[i].late ? " (made only now)" : "", a, b, b - last);
            if (of[i].fresh) last = b;
        }
        wgpuBufferUnmap(read), state = 0, n = 0;
    }
} clock_;
void encode(WGPUCommandEncoder enc, bool present) {
    if (!plan.run && !plan.take) return;
    post::drain();
    wgpuQueueWriteBuffer(g_queue, words, 0, plan.words, sizeof plan.words);
    if (plan.take) run_on(enc, group, take, w, h), plan.take = false;
    if (!plan.run || !present) return;
    plan.run = false;
    if (!clock_.on()) { run_on(enc, group, put, w, h); return; }
    WGPUPassTimestampWrites tw = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    tw.querySet = clock_.set, tw.beginningOfPassWriteIndex = clock_.n * 2, tw.endOfPassWriteIndex = clock_.n * 2 + 1;
    run_on(enc, group, put, w, h, &tw);
    static std::uint64_t before = 0;
    clock_.of[clock_.n++] = {mid::g_in_tick ? show_v : static_cast<double>(g_seen_frame.load(std::memory_order_relaxed)), on_screen != before, on_screen < due};
    before = on_screen;
    if (clock_.n == Clock::kSlots) {
        wgpuCommandEncoderResolveQuerySet(enc, clock_.set, 0, Clock::kSlots * 2, clock_.out, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, clock_.out, 0, clock_.read, 0, Clock::kSlots * 16);
        clock_.state = 1;
    }
}

// ms for a picture of a film on this card with the network of now, all of it, one of two moments (an idle card runs slowly at first)
double speed() {
    if (!room(640, 416)) return 1e9;
    double best = 1e9, all = 0;
    for (int i = 0; i < 40 && all < 250; ++i) {
        const auto t = std::chrono::steady_clock::now();
        if (!dry_run()) break;
        wgpuDevicePoll(g_device, true, nullptr);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        if (i) best = std::min(best, ms);
        all += ms;
    }
    forget();
    for (Pic &q : ring) q = Pic{};
    return best;
}
bool net_ready() {   // the big network: the films' own, or the one of the scenery
    if (net.ready()) return true;
    const std::string scenery = os::env("PS2_HD_SCENERY_NET"), own = os::env("PS2_FILM_NET");
    const std::size_t cut = scenery.find_last_of("/\\");
    hdmade::Net of_films;
    const bool mine = of_films.load(!own.empty() ? own : (cut == std::string::npos ? std::string() : scenery.substr(0, cut + 1)) + "hd-films.net");
    if (!mine && g_made_net.weight.empty() && (scenery.empty() || !g_made_net.load(scenery))) return false;
    if (!mine) std::fprintf(stderr, "[gpu] films: hd-films.net is not there, so they go through the network of the scenery\n");
    return net.init(g_device, g_queue, mine ? of_films : g_made_net, g_half_floats && os::env("PS2_HD_CHIP_HALF") != "0");
}
#include "film_all.inc"
void init() {
    level = 0, times = 0, w = h = 0, job.on = stepped_down = by_files = false;
    const std::string want = os::env("PS2_FILM_HD");   // 1: through the network this card has the time for; (tests) 2: the big one, small: the small one
    if (want != "1" && want != "2" && want != "small") return;
    const auto t0 = std::chrono::steady_clock::now();
    by_time = want == "1" && os::env("PS2_GPU_INTEGRATED") != "1";
    double big_ms = 0, small_ms = 0;
    if (want == "2" || by_time) {
        const std::string scenery = os::env("PS2_HD_SCENERY_NET");
        if (g_chip.ready() || (!scenery.empty() && (!g_made_net.weight.empty() || g_made_net.load(scenery)) && chip_ready())) {
            net_ms = g_chip_ms * 0.29, big_ms = net_ms + kFollowMs;   // (640 x 416 and its border)
            if (want == "2" || big_ms < 56) { if (net_ready() && (want == "2" || big_ms < 28)) times = 4; }   // (up to twice too slow: perhaps the card was only busy, see consider)
            if (!g_chip_mode) g_chip.release();
        }
    }
    if (!times && want != "2") {
        times = 2, small_ms = speed();
        if (want != "small" && small_ms > 14) times = 0;
        w = h = 0;
    }
    if (times && !programs()) times = 0;
    level = times || net.ready() || kept::on() ? 1 : 0;
    std::fprintf(stderr, "[gpu] films: %s (a picture takes this card about %.1f ms through the big network, %.1f through the small one; 0: not tried; ready in %.0f ms)\n",
                 times == 4 ? "made four times as large" : times ? "made twice as large" : "as large as they are", big_ms, small_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (kept::on()) std::fprintf(stderr, "[gpu] films: the ones made beforehand are read from %s\n", os::env("PS2_HD_FILMS_DIR").c_str());
    if (const std::string disc = os::env("PS2_HD_FILMS_ALL"); !disc.empty()) all::make(disc);
}
}
