struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read_write> vram: array<atomic<u32>>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage, read> data: array<u32>;
@group(0) @binding(4) var<storage, read_write> clut: array<u32>;
@group(0) @binding(5) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(6) var<storage, read> cache: array<u32>;
@group(0) @binding(7) var<storage, read_write> decoded: array<u32>;
@group(0) @binding(8) var<storage, read> data4: array<vec4<u32>>;   // `data` again, read four words at a time (raster_light)

override SCALE: u32 = 1u;
override TILE: u32 = 16u;
// The tile lists are kept per strip of two pixel rows (gpu.cpp PS2_GPU_STRIPS, tiles.hpp): a tile's table entry holds one list per strip, and each
// strip is drawn by a workgroup of its own (TILE x 2 threads: ROWS = 2), which walks only the strip's list. One workgroup per strip, not four strips in
// one TILE x TILE workgroup: the list's start and length must be the same for the whole workgroup, or the compiler reads every shape per thread
// (a first try that took the strip from the thread's row ran the raster program 2.8 times as long on Intel graphics, with the same pictures).
override STRIPS: bool = false;
override ROWS: u32 = 16u;  // rows of a raster workgroup: TILE, or 2 with STRIPS or SPLIT (set by gpu.cpp)
// Split tiles (gpu.cpp PS2_GPU_STRIPS=2): the lists stay per tile, as without strips, but each strip of two pixel rows of a tile is drawn by a
// workgroup of its own (TILE x 2 threads, ROWS = 2), which walks the tile's whole list. On a laptop's Intel graphics this alone gave most of what
// the lists per strip saved in the God of War fights, with no extra work for the processor.
override SPLIT: bool = false;

override EXPLICIT_FMA: bool = false;
// Mipmap levels (docs/mipmap.md). The program that reads them takes about twice as long to translate on FXC (Direct3D 12 without DXC), so
// the host builds the draw program twice: HAS_MIP = false (plain, the one every draw without mipmap words uses, built at start) and
// HAS_MIP = true (built in the background, used by the batches that carry a mipmap table). With false every use below folds away.
override HAS_MIP: bool = false;

// Where a*b+c is fused into one rounding differs between shader compilers: FXC and the graphics drivers fuse their own way and
// Microsoft's DXC another, which moved a colour or a texel position by the last bit on a few pixels (docs/speed.md, section DXC).
// With EXPLICIT_FMA the sums below are written as fma() in the order the other compilers' pictures show (checked by the memory
// fingerprint of two saved frames), so DXC draws the same picture. Without it the plain expressions stay as they always were.
fn lerp1(a: f32, b: f32, t: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(b - a, t, a);
    }
    return a + (b - a) * t;
}

fn lerp4(a: vec4<f32>, b: vec4<f32>, t: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(b - a, vec4<f32>(t), a);
    }
    return a + (b - a) * t;
}

fn bary1(a: f32, b: f32, c: f32, w1: f32, w2: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(c - a, w2, fma(b - a, w1, a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

fn bary4(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, w1: f32, w2: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(c - a, vec4<f32>(w2), fma(b - a, vec4<f32>(w1), a));
    }
    return a + (b - a) * w1 + (c - a) * w2;
}

fn weighted4(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, w0: f32, w1: f32, w2: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(c, vec4<f32>(w2), fma(a, vec4<f32>(w0), b * w1));
    }
    return a * w0 + b * w1 + c * w2;
}

fn weighted2(a: vec4<f32>, b: vec4<f32>, t: f32) -> vec4<f32> {
    if (EXPLICIT_FMA) {
        return fma(b, vec4<f32>(t), a * (1.0 - t));
    }
    return a * (1.0 - t) + b * t;
}

fn cross2(a: f32, b: f32, c: f32, d: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(a, b, -(c * d));
    }
    return a * b - c * d;
}

fn sum2(a: f32, b: f32, w1: f32, w2: f32) -> f32 {
    if (EXPLICIT_FMA) {
        return fma(b, w2, a * w1);
    }
    return a * w1 + b * w2;
}

const PSMCT32: u32 = 0x00u;
const PSMCT24: u32 = 0x01u;
const PSMCT16: u32 = 0x02u;
const PSMCT16S: u32 = 0x0Au;
const PSMT8: u32 = 0x13u;
const PSMT4: u32 = 0x14u;
const PSMT8H: u32 = 0x1Bu;
const PSMT4HL: u32 = 0x24u;
const PSMT4HH: u32 = 0x2Cu;
const PSMZ32: u32 = 0x30u;
const PSMZ24: u32 = 0x31u;
const PSMZ16: u32 = 0x32u;
const PSMZ16S: u32 = 0x3Au;

const T_OFF32: u32 = 0u;
const T_OFFZ32: u32 = 2048u;
const T_OFF16: u32 = 4096u;
const T_OFF16S: u32 = 8192u;
const T_OFFZ16: u32 = 12288u;
const T_OFFZ16S: u32 = 16384u;
const T_OFF8: u32 = 20480u;
const T_OFF4: u32 = 28672u;

const CLUT_ENTRIES: u32 = 512u;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

fn page_addr(bp: u32, bw: u32, x: u32, y: u32, pw: u32, ph: u32) -> u32 {
    let per_row = max(1u, bw * 64u / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

fn locate(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> Loc {
    var a = 0u;
    var shift = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        }
        case 0x31u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x32u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x3Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        }
        case 0x14u {
            let n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + n / 2u;
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        }
        case 0x1Bu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        }
        default {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        }
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

// The three formats of a setup (colour read by the texture, frame, depth) are worked out once per setup by the processor (fmt_words in gpu.cpp)
// and stored after the setup's 25 fields: worked out here they cost every tile pass the same long switch again.
fn fmt_at(at: u32) -> Fmt {
    return Fmt(data[at], data[at + 1u], data[at + 2u], data[at + 3u], data[at + 4u]);
}

fn addr(f: Fmt, x: u32, y: u32) -> Loc {
    let pws = f.bits & 15u;
    let phs = (f.bits >> 4u) & 15u;
    let amask = (f.bits >> 8u) & 3u;
    let nbit = (f.bits >> 10u) & 1u;
    let n = tables[f.table + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    let a = f.base + ((x >> pws) + (y >> phs) * f.per_row) * 8192u + (n >> nbit);
    return Loc((a & 0x3FFFFFu) >> 2u, (f.bits >> 11u) + (a & amask) * 8u + (n & nbit) * 4u, f.mask);
}

fn load_at(l: Loc, k: u32) -> u32 {
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32) -> u32 {
    let l = locate(psm, bp, bw, x, y);
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> u32 {
    return read_sample(psm, bp, bw, x, y, 0u);
}

// Changes the bits of one pixel that is only part of a word (16-bit and 24-bit formats, 8- and 4-bit uploads) while the threads
// of its neighbours change theirs: `old` is what the pixel's bits are now (shifted down, as load_at gives them), `value` what they
// become. One atomic XOR flips exactly the bits that differ, whatever the neighbours do to their own bits in the meantime; the
// earlier atomic AND followed by an atomic OR cost two read-modify-write trips to memory (lane glow, docs/speed.md). Nothing is
// written when nothing changes.
fn store_diff(l: Loc, k: u32, old: u32, value: u32) {
    let flip = (old ^ value) & l.mask;
    if (flip != 0u) {
        atomicXor(&vram[l.word * SCALE * SCALE + k], flip << l.shift);
    }
}

fn store(l: Loc, k: u32, value: u32) {
    let w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        atomicStore(&vram[w], value);
        return;
    }
    store_diff(l, k, (atomicLoad(&vram[w]) >> l.shift) & l.mask, value);
}

// HDR: the light a sample of the picture has above 255, which the console cuts off, is kept beside the picture: word w of the graphics memory
// has it at w + OVER (red, green, blue, 10 bits each, in steps of the picture's own). The picture itself is the same to the bit. 0: not kept.
override OVER: u32 = 0u;
var<private> tap_over: vec3<i32> = vec3<i32>(0);   // that light of the last read of a picture the GS drew
fn over_open(v: u32) -> vec3<i32> { return vec3<i32>(vec3<u32>(v & 1023u, (v >> 10u) & 1023u, (v >> 20u) & 1023u)); }
fn over_pack(v: vec3<i32>) -> u32 {
    let c = vec3<u32>(clamp(v, vec3<i32>(0), vec3<i32>(1023)));
    return c.x | (c.y << 10u) | (c.z << 20u);
}
fn over_store(at: u32, v: u32) {
    if (atomicLoad(&vram[at + OVER]) != v) {
        atomicStore(&vram[at + OVER], v);
    }
}
fn over_mix(a: u32, b: u32, c: u32, d: u32, fx: f32, fy: f32) -> vec3<i32> {
    if ((a | b | c | d) == 0u) {
        return vec3<i32>(0);
    }
    return vec3<i32>(mix(mix(vec3<f32>(over_open(a)), vec3<f32>(over_open(b)), fx), mix(vec3<f32>(over_open(c)), vec3<f32>(over_open(d)), fx), fy));
}
// (what the processor uploads has none)
fn over_clear(psm: u32, at: u32) {
    if (OVER != 0u && (psm <= PSMCT16 || psm == PSMCT16S)) {
        over_store(at, 0u);
    }
}

fn write_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32, value: u32) {
    let l = locate(psm, bp, bw, x, y);
    store(l, k, value);
    over_clear(psm, l.word * SCALE * SCALE + k);
}

fn write_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32, value: u32) {
    let l = locate(psm, bp, bw, x, y);
    for (var k = 0u; k < SCALE * SCALE; k = k + 1u) {
        store(l, k, value);
        over_clear(psm, l.word * SCALE * SCALE + k);
    }
}

fn bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = data[w] >> s;
    if (s + count > 32u) {
        v = v | (data[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

fn cache_bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = cache[w] >> s;
    if (s + count > 32u) {
        v = v | (cache[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}


// One upload command: records of 12 words (prm(0) where, prm(1) how many), one thread per pixel in the order the pixels arrive. With prm(3) = 1
// (gpu.cpp emit_pre, PS2_GPU_UPLOAD_BLOCKS) the records have 16 words and each workgroup takes an 8 x 8 square of a record's rectangle instead:
// word 11 is the record's first square, 12 and 13 the column and row of its top-left square, 14 the squares per row. The same pixel gets the same
// value through the same write as before; only which thread does it changes. The squares make the threads that run side by side write
// neighbouring places of graphics memory (a 32-bit texture's 8 x 8 block is 256 bytes in a row), and the search for the record and the
// division of a pixel's number by the row width are done once per square instead of once per pixel.
@compute @workgroup_size(64)
fn upload(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_index) lid: u32) {
    let records = prm(0u);
    var r = 0u;
    var k = 0u;
    var x = 0u;
    var y = 0u;
    if (prm(3u) == 1u) {
        let g = wid.x + wid.y * 1024u;
        if (g >= prm(2u)) {
            return;
        }
        var lo = 0u;
        var hi = prm(1u);
        while (hi - lo > 1u) {
            let mid = (lo + hi) / 2u;
            if (data[records + mid * 16u + 11u] <= g) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        r = records + lo * 16u;
        let b = g - data[r + 11u];
        let across = data[r + 14u];
        let row = b / across;
        let ux = (data[r + 12u] + b - row * across) * 8u + (lid & 7u);
        let uy = (data[r + 13u] + row) * 8u + (lid >> 3u);
        let rrw = data[r + 5u];
        let dx = ux - data[r + 3u];
        let dy = uy - data[r + 4u];
        k = dy * rrw + dx - data[r + 6u];
        if (dx >= rrw || dy > 0x7FFu || k >= data[r + 7u]) {
            return;
        }
        x = ux & 0x7FFu;
        y = uy & 0x7FFu;
    } else {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    var lo = 0u;
    var hi = prm(1u);
    while (hi - lo > 1u) {
        let mid = (lo + hi) / 2u;
        if (data[records + mid * 12u + 11u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    r = records + lo * 12u;
    k = i - data[r + 11u];
    let rrw = data[r + 5u];
    let p = data[r + 6u] + k;
    x = (data[r + 3u] + p % rrw) & 0x7FFu;
    y = (data[r + 4u] + p / rrw) & 0x7FFu;
    }
    let bpp = data[r + 10u] & 0xFFu;
    var v = 0u;
    if ((data[r + 10u] & 0x80000000u) != 0u) {
        v = cache_bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    } else {
        v = bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    }
    let psm = data[r + 2u];
    // A depth buffer that is put back as it was read (Digital Devil Saga reads its depth and writes it back in every frame)
    // keeps its finer samples: a read gives the first sample of each pixel, and a write of that same value would otherwise
    // replace the finer depth of a scaled picture with one value per pixel, and the shapes drawn against it afterwards (lights
    // a hair in front of a slanted ceiling) would fail in stripes. A changed value is written to every sample as before.
    if (SCALE > 1u && (psm == 0x30u || psm == 0x31u || psm == 0x32u || psm == 0x3Au)) {
        let l = locate(psm, data[r], data[r + 1u], x, y);
        if (((atomicLoad(&vram[l.word * SCALE * SCALE]) >> l.shift) & l.mask) == (v & l.mask)) {
            return;
        }
    }
    write_pixel(psm, data[r], data[r + 1u], x, y, v);
}

@compute @workgroup_size(64)
fn copy_read(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let n = SCALE * SCALE;
    if (i >= w * prm(6u) * n) {
        return;
    }
    let pixel = i / n;
    let x = (prm(3u) + pixel % w) & 0x7FFu;
    let y = (prm(4u) + pixel / w) & 0x7FFu;
    // TRXREG allows up to 4095 x 4095 pixels, more than the copy area of `scratch` holds: such a copy keeps what fits (an explicit
    // bound, so the draw program needs no run-time checks from wgpu, gpu.cpp PS2_GPU_TRUSTED)
    if (i >= arrayLength(&scratch)) {
        return;
    }
    scratch[i] = read_sample(prm(2u), prm(0u), prm(1u), x, y, i % n);
}

@compute @workgroup_size(64)
fn copy_write(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let h = prm(6u);
    let n = SCALE * SCALE;
    if (i >= w * h * n) {
        return;
    }
    let dir = prm(7u);
    let k = i % n;
    let x = (i / n) % w;
    let y = (i / n) / w;
    var sx = x;
    var sy = y;
    if ((dir & 1u) != 0u) {
        sx = w - 1u - x;
    }
    if ((dir & 2u) != 0u) {
        sy = h - 1u - y;
    }
    let src_at = (sy * w + sx) * n + k;
    if (src_at >= arrayLength(&scratch)) {
        return;
    }
    write_sample(prm(2u), prm(0u), prm(1u), (prm(3u) + x) & 0x7FFu, (prm(4u) + y) & 0x7FFu, k, scratch[src_at]);
}

// The colour palette load `k` of record `r` reads from graphics memory.
fn clut_read(r: u32, k: u32) -> u32 {
    let cbp = data[r + 2u];
    let cpsm = data[r + 3u];
    if (data[r + 4u] != 0u) {
        return read_pixel(cpsm, cbp, data[r + 7u], data[r + 8u] * 16u + k, data[r + 9u]);
    }
    var x = k & 7u;
    var y = k >> 3u;
    if (data[r + 6u] != 0u) {
        let j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
        x = j & 15u;
        y = j >> 4u;
    }
    return read_pixel(cpsm, cbp, 1u, x, y);
}

// Which of its own entries a palette load with the slot entries `d` writes into slot entry j: 0 .. d >> 16 - 1, else d >> 16 or more. `d` is
// record word 10 (gpu.cpp, load_clut): the first slot entry it writes in the low half (CSA * 16 with CSM2, CSA's 16 of the low 256 with CSM1,
// 0 for 8-bit indices with CSM1) and how many it writes in the high half (16 for 4-bit indices, 256 for 8-bit); the entries wrap at 512.
fn clut_entry(d: u32, j: u32) -> u32 {
    return (j - (d & 0xFFFFu)) & 511u;
}

const CLUT_CHUNK: u32 = 16u;
const CLUT_NONE: u32 = 0xFFFFFFFFu;

// The palette loads of one command, records prm(0) on, prm(1) of them. Load n fills slot data[r + 1] with the slot before it (data[r]) and
// then its own 16 or 256 entries; the loads of a command use consecutive slots, each the one before's destination (gpu.cpp, load_clut), and
// no slot twice. One after another in one workgroup with a barrier between them, a command of a few hundred loads kept one part of the chip
// busy for most of a millisecond. Now every thread keeps two of the 512 entries in hand and writes them into each load's slot itself, so no
// load waits for the slot before it to land in memory, and the loads are cut into chunks of CLUT_CHUNK, one chunk per workgroup: a chunk's
// entries start from what the last earlier load that writes each entry read (looked for four loads at a time), else from the slot before the
// first load, which is what they held one by one. Graphics memory does not change during the command, so every read gives what it gave then.
@compute @workgroup_size(256)
fn load_clut(@builtin(local_invocation_index) k: u32, @builtin(workgroup_id) wid: vec3<u32>, @builtin(num_workgroups) groups: vec3<u32>) {
    let first = prm(0u);
    let count = prm(1u);
    let before = data[first] * CLUT_ENTRIES;
    let j0 = k;
    let j1 = k + 256u;
    for (var c = wid.x * CLUT_CHUNK; c < count; c = c + groups.x * CLUT_CHUNK) {
        var m0 = CLUT_NONE;
        var m1 = CLUT_NONE;
        var e0 = 0u;
        var e1 = 0u;
        var m = c;
        while (m > 0u && (m0 == CLUT_NONE || m1 == CLUT_NONE)) {
            var d = vec4<u32>(0u);  // 0: writes no entry
            d.x = data[first + (m - 1u) * 12u + 10u];
            if (m > 1u) {
                d.y = data[first + (m - 2u) * 12u + 10u];
            }
            if (m > 2u) {
                d.z = data[first + (m - 3u) * 12u + 10u];
            }
            if (m > 3u) {
                d.w = data[first + (m - 4u) * 12u + 10u];
            }
            for (var i = 0u; i < 4u; i = i + 1u) {
                let di = d[i];
                let a = clut_entry(di, j0);
                let b = clut_entry(di, j1);
                if (m0 == CLUT_NONE && a < (di >> 16u)) {
                    m0 = m - 1u - i;
                    e0 = a;
                }
                if (m1 == CLUT_NONE && b < (di >> 16u)) {
                    m1 = m - 1u - i;
                    e1 = b;
                }
            }
            m = m - min(m, 4u);
        }
        var v0 = 0u;
        var v1 = 0u;
        if (m0 != CLUT_NONE) {
            v0 = clut_read(first + m0 * 12u, e0);
        } else {
            v0 = clut[before + j0];
        }
        if (m1 != CLUT_NONE) {
            v1 = clut_read(first + m1 * 12u, e1);
        } else {
            v1 = clut[before + j1];
        }
        let end = min(c + CLUT_CHUNK, count);
        for (var n = c; n < end; n = n + 1u) {
            let r = first + n * 12u;
            let d = data[r + 10u];
            let a = clut_entry(d, j0);
            let b = clut_entry(d, j1);
            if (a < (d >> 16u)) {
                v0 = clut_read(r, a);
            }
            if (b < (d >> 16u)) {
                v1 = clut_read(r, b);
            }
            let dst = data[r + 1u] * CLUT_ENTRIES;
            clut[dst + j0] = v0;
            clut[dst + j1] = v1;
        }
    }
}

fn display_rgb(psm: u32, value: u32) -> vec3<f32> {
    var c = value;
    if (psm == PSMCT16 || psm == PSMCT16S) {
        c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
    }
    return vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu));
}

// A picture the processor uploads straight into the shown buffer (Final Fantasy X's films: 16 x 16 blocks put in the frame buffer, no
// draw) has one colour in all the samples of a pixel, and upscaled it showed as blocks of SCALE x SCALE. Shown, such a pixel is made
// from the console-size picture around it with Catmull-Rom weights, kept within its four nearest pixels (no bright or dark halos).
// Only in the pages display_params marks (uploaded in the last frames, prm 20..35) and only where the samples of the pixel are all one:
// what the game draws over the film (subtitles) keeps its upscaled samples.
// FILM_SOFT (default): the weights are the cubic B-spline's (a smooth curve with no overshoot, so nothing to keep within the nearest
// pixels): a 640 x 416 film shown on a 1440p screen kept the steps of its pixels and of its MPEG blocks with Catmull-Rom (rows of plateaus
// that read as horizontal lines). FILM_SOFT = false: Catmull-Rom kept within the four nearest pixels, as before.
override FILM_SOFT: bool = true;

fn bspline(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    let g = 1.0 - f;
    return vec4<f32>(g * g * g / 6.0, (3.0 * f3 - 6.0 * f2 + 4.0) / 6.0, (-3.0 * f3 + 3.0 * f2 + 3.0 * f + 1.0) / 6.0, f3 / 6.0);
}

fn display_smooth(psm: u32, gx: u32, sy: u32) -> u32 {
    let w = i32(prm(5u));
    var rows = i32(prm(6u));
    if (prm(7u) != 0u) {
        rows = (rows + 1) / 2;
    }
    let fx = (f32(gx) + 0.5) / f32(SCALE) - 0.5;
    let fy = (f32(sy) + 0.5) / f32(SCALE) - 0.5;
    let x0 = i32(floor(fx));
    let y0 = i32(floor(fy));
    var wx = catmull(fx - f32(x0));
    var wy = catmull(fy - f32(y0));
    if (FILM_SOFT) {
        wx = bspline(fx - f32(x0));
        wy = bspline(fy - f32(y0));
    }
    var sum = vec3<f32>(0.0);
    var lo = vec3<f32>(255.0);
    var hi = vec3<f32>(0.0);
    for (var j = 0; j < 4; j = j + 1) {
        let yy = prm(4u) + u32(clamp(y0 - 1 + j, 0, rows - 1));
        var row = vec3<f32>(0.0);
        for (var i = 0; i < 4; i = i + 1) {
            let xx = prm(3u) + u32(clamp(x0 - 1 + i, 0, w - 1));
            let c = display_rgb(psm, read_sample(psm, prm(0u), prm(1u), xx, yy, 0u));
            row = row + c * wx[i];
            if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
                lo = min(lo, c);
                hi = max(hi, c);
            }
        }
        sum = sum + row * wy[j];
    }
    var v = clamp(sum, vec3<f32>(0.0), vec3<f32>(255.0));
    if (!FILM_SOFT) {
        v = clamp(sum, lo, hi);
    }
    return u32(round(v.x)) | (u32(round(v.y)) << 8u) | (u32(round(v.z)) << 16u) | 0xFF000000u;
}

fn display_one_colour(psm: u32, x: u32, y: u32) -> bool {
    let l = locate(psm, prm(0u), prm(1u), x, y);
    let first = load_at(l, 0u);
    for (var k = 1u; k < SCALE * SCALE; k = k + 1u) {
        if (load_at(l, k) != first) {
            return false;
        }
    }
    return true;
}

@compute @workgroup_size(8, 8)
fn display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    if (gid.x >= w || gid.y >= h) {
        return;
    }
    let psm = prm(2u);
    var sy = gid.y;
    if (prm(7u) != 0u) {
        sy = gid.y / 2u;
    }
    let tx = prm(3u) + gid.x / SCALE;
    let ty = prm(4u) + sy / SCALE;
    var film = false;
    if (SCALE > 1u && prm(19u) != 0u) {
        let page = (locate(psm, prm(0u), prm(1u), tx, ty).word >> 11u) & 511u;
        film = ((prm(20u + page / 32u) >> (page % 32u)) & 1u) != 0u && display_one_colour(psm, tx, ty);
    }
    var c = 0u;
    var over = 0u;
    if (film) {
        c = display_smooth(psm, gid.x, sy);
    } else {
        c = read_sample(psm, prm(0u), prm(1u), tx, ty, (sy % SCALE) * SCALE + gid.x % SCALE);
        if (psm == PSMCT16 || psm == PSMCT16S) {
            c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
        }
        c = c | 0xFF000000u;
        if (OVER != 0u && psm <= PSMCT24) {
            over = atomicLoad(&vram[locate(psm, prm(0u), prm(1u), tx, ty).word * SCALE * SCALE + (sy % SCALE) * SCALE + gid.x % SCALE + OVER]);
        }
    }
    // The second read circuit (prm 9..18): its rectangle goes over the picture of the main one (PMODE ALP is 0xFF, all of it shows).
    if (prm(9u) != 0u) {
        let lx = i32(gid.x) - bitcast<i32>(prm(15u)) * i32(SCALE);
        let ly = i32(gid.y) - bitcast<i32>(prm(16u)) * i32(SCALE);
        if (lx >= 0 && ly >= 0 && u32(lx) < prm(17u) * SCALE && u32(ly) < prm(18u) * SCALE) {
            var oy = u32(ly);
            if (prm(7u) != 0u) {
                oy = oy / 2u;
            }
            let opsm = prm(12u);
            var o = read_sample(opsm, prm(10u), prm(11u), prm(13u) + u32(lx) / SCALE, prm(14u) + oy / SCALE, (oy % SCALE) * SCALE + u32(lx) % SCALE);
            if (opsm == PSMCT16 || opsm == PSMCT16S) {
                o = ((o & 0x1Fu) << 3u) | ((o & 0x3E0u) << 6u) | ((o & 0x7C00u) << 9u);
            }
            c = o | 0xFF000000u;
            over = 0u;
            if (OVER != 0u && opsm <= PSMCT24) {
                over = atomicLoad(&vram[locate(opsm, prm(10u), prm(11u), prm(13u) + u32(lx) / SCALE, prm(14u) + oy / SCALE).word * SCALE * SCALE + (oy % SCALE) * SCALE + u32(lx) % SCALE + OVER]);
            }
        }
    }
    // DISPLAY allows pictures up to 2048 x 2048, more than a field's area of `scratch` holds: never write past its end
    let at = prm(8u) + gid.y * w + gid.x;
    if (OVER != 0u) {   // (scratch: OVER words of copies, OVER words of the two fields, the fields' light, the copies' light)
        if (at < 2u * OVER) {
            scratch[at] = c;
            scratch[at + OVER] = over;
        }
    } else if (at < arrayLength(&scratch)) {
        scratch[at] = c;
    }
}

struct Setup {
    flags: u32,
    fbp: u32,
    fbw: u32,
    fpsm: u32,
    fbmsk: u32,
    zbp: u32,
    zpsm: u32,
    modes: u32,
    aref: u32,
    fix: u32,
    scax0: i32,
    scax1: i32,
    scay0: i32,
    scay1: i32,
    tbp: u32,
    tbw: u32,
    tpsm: u32,
    tw: u32,
    th: u32,
    cpsm: u32,
    csa: u32,
    minu: u32,
    maxu: u32,
    minv: u32,
    maxv: u32,
    ta0: u32,
    ta1: u32,
    fogcol: u32,
    clut: u32,
    zmax: u32,
    dec: u32,
    tf: Fmt,
    ff: Fmt,
    zf: Fmt,
    // Mipmapping (make_mip in gpu.cpp, docs/mipmap.md): 0 when the texture is sampled as before, else TEX1's fields; `mip_at` is where the
    // setup's table entry starts (word 0 is `mip`, words 1 to 6 the base pointer and buffer width of levels 1 to 6).
    mip: u32,
    mip_at: u32,
}

const F_IIP: u32 = 1u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_ABE: u32 = 8u;
const F_FST: u32 = 16u;
const F_ZMSK: u32 = 32u;
const F_ATE: u32 = 64u;
const F_DATE: u32 = 128u;
const F_DATM: u32 = 256u;
const F_ZTE: u32 = 512u;
const F_PABE: u32 = 1024u;
const F_COLCLAMP: u32 = 2048u;
const F_FBA: u32 = 4096u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;

fn load_setup(at: u32) -> Setup {
    var s: Setup;
    s.flags = data[at];
    s.fbp = data[at + 1u];
    s.fbw = data[at + 2u];
    s.fpsm = data[at + 3u];
    s.fbmsk = data[at + 4u];
    s.zbp = data[at + 5u];
    s.zpsm = data[at + 6u];
    s.modes = data[at + 7u];
    s.aref = data[at + 8u];
    s.fix = data[at + 9u];
    s.scax0 = i32(data[at + 10u] & 0xFFFFu);
    s.scax1 = i32(data[at + 10u] >> 16u);
    s.scay0 = i32(data[at + 11u] & 0xFFFFu);
    s.scay1 = i32(data[at + 11u] >> 16u);
    s.tbp = data[at + 12u];
    s.tbw = data[at + 13u];
    s.tpsm = data[at + 14u];
    s.tw = data[at + 15u] & 0xFFu;
    s.th = data[at + 15u] >> 8u;
    s.cpsm = data[at + 16u];
    s.csa = data[at + 17u];
    s.minu = data[at + 18u] & 0xFFFFu;
    s.maxu = data[at + 18u] >> 16u;
    s.minv = data[at + 19u] & 0xFFFFu;
    s.maxv = data[at + 19u] >> 16u;
    s.ta0 = data[at + 20u] & 0xFFu;
    s.ta1 = (data[at + 20u] >> 8u) & 0xFFu;
    s.fogcol = data[at + 21u];
    s.clut = data[at + 22u];
    s.zmax = data[at + 23u];
    s.dec = data[at + 24u];
    s.tf = fmt_at(at + 25u);
    s.ff = fmt_at(at + 30u);
    s.zf = fmt_at(at + 35u);
    s.mip = 0u;
    s.mip_at = 0u;
    return s;
}

fn has(s: Setup, f: u32) -> bool {
    return (s.flags & f) != 0u;
}

fn mode(s: Setup, shift: u32, bits: u32) -> u32 {
    return (s.modes >> shift) & ((1u << bits) - 1u);
}

fn clamp255(v: i32) -> i32 {
    return clamp(v, 0, 255);
}

fn expand16(c: u32, s: Setup) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = s.ta0;
    if ((c & 0x8000u) != 0u) {
        a = s.ta1;
    } else if (has(s, F_AEM) && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn texel_x(s: Setup, xi: i32) -> u32 {
    return u32(wrap_coord(xi, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu));
}

fn texel_y(s: Setup, yi: i32) -> u32 {
    return u32(wrap_coord(yi, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv));
}

var<private> snapshot_lo: u32 = 0u;
var<private> snapshot_hi: u32 = 0u;
// The copy keeps `snapshot_run` words of every `snapshot_stride` (whole pages of a rectangle of the frame); between the runs it holds old data, never read.
var<private> snapshot_stride: u32 = 1u;
var<private> snapshot_run: u32 = 1u;
// A sprite that copies a rendered picture (a colour or depth format) at almost 1:1 but not exactly, with a slight zoom or a
// fractional offset, reads it on the inner-resolution grid (rt_copy, set per pixel in shade_at): texel X / SCALE and sub-sample
// X % SCALE on each axis. Read on the console's grid with the output pixel's own sub-sample, such a copy lands up to one console
// pixel off at SCALE > 1, and the picture blended over the frame draws a blocky fringe around everything with contrast. Digital
// Devil Saga blends the last frame, 0.2 % larger and half a pixel off, over each new one (an afterimage glow); exact 1:1 copies
// are unchanged.
var<private> rt_copy: bool = false;
// 1 / snapshot_stride, so that in_snapshot finds the place in a run without an integer division (the chip has none: it costs a long sequence)
var<private> snapshot_inv: f32 = 1.0;

// Whether graphics memory word `word` is in the batch's snapshot: inside its range and within one of its runs. The remainder by the stride
// comes from a float quotient that is at most one off for these numbers (word counts below 2^24), then put right: exactly what % gives.
fn in_snapshot(word: u32) -> bool {
    if (word < snapshot_lo || word >= snapshot_hi) {
        return false;
    }
    if (snapshot_run >= snapshot_stride) {
        return true;
    }
    let d = word - snapshot_lo;
    var r = i32(d) - i32(u32(f32(d) * snapshot_inv) * snapshot_stride);
    if (r < 0) {
        r = r + i32(snapshot_stride);
    }
    if (r >= i32(snapshot_stride)) {
        r = r - i32(snapshot_stride);
    }
    return u32(r) < snapshot_run;
}

fn load_texel(l: Loc, k: u32) -> u32 {
    if (in_snapshot(l.word)) {
        return (scratch[(l.word - snapshot_lo) * SCALE * SCALE + k] >> l.shift) & l.mask;
    }
    return load_at(l, k);
}

fn fetch_sub(s: Setup, xs: i32, ys: i32) -> u32 {
    let n = i32(SCALE);
    let tx = select(xs / n, (xs - n + 1) / n, xs < 0);
    let ty = select(ys / n, (ys - n + 1) / n, ys < 0);
    return fetch(s, tx, ty, u32(ys - ty * n) * SCALE + u32(xs - tx * n));
}

fn unpack4(c: u32) -> vec4<f32> {
    return vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}

// A bilinear read on the inner-resolution grid (u, v in inner texels, the half-texel shift already taken off).
fn bilinear_sub(s: Setup, u: f32, v: f32) -> vec4<f32> {
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    let top = lerp4(unpack4(fetch_sub(s, x0, y0)), unpack4(fetch_sub(s, x0 + 1, y0)), fx);
    let bottom = lerp4(unpack4(fetch_sub(s, x0, y0 + 1)), unpack4(fetch_sub(s, x0 + 1, y0 + 1)), fx);
    return lerp4(top, bottom, fy);
}

// The console's bilinear filter spreads over one console texel each way (a tent of half-width 1); on the inner grid that tent is
// exactly the sum of inner-grid bilinear reads at offsets m = -(SCALE-1)..SCALE-1 inner texels, weighted (SCALE - |m|) per axis
// (the tent is linear between multiples of 1/SCALE). So the copy keeps the inner resolution and the blur the game asked for: a
// narrower blur showed the previous frame's fine stripes crisp next to the current ones (flickering lines on striped lights).
fn sample_scaled(s: Setup, uin: f32, vin: f32) -> u32 {
    let nf = f32(SCALE);
    if (!has(s, F_BILINEAR)) {
        return fetch_sub(s, nearest(uin * nf), nearest(vin * nf));
    }
    let u = uin * nf - 0.5;
    let v = vin * nf - 0.5;
    let n = i32(SCALE);
    var acc = vec4<f32>(0.0);
    // At 2x the nine bilinear reads cover 4x4 texels: each is read once (16 reads instead of 36, kept packed: fewer registers), and
    // the same sums are made in the same order (the weights 1, 2 and 4 are powers of two: with a fused multiply-add or without, the same).
    // Only when the nine offsets land on consecutive texels, as they do unless a float rounding moves one; else the loop as before.
    // The zoomed copies of Final Fantasy X's boss entries took 15 -> 8.2 ms on an AMD chip inside a Ryzen at 2x (23/12).
    if (SCALE == 2u) {
        let ux0 = u + f32(-1);
        let ux1 = u + f32(0);
        let ux2 = u + f32(1);
        let vy0 = v + f32(-1);
        let vy1 = v + f32(0);
        let vy2 = v + f32(1);
        let x0 = i32(floor(ux0));
        let y0 = i32(floor(vy0));
        if (i32(floor(ux1)) == x0 + 1 && i32(floor(ux2)) == x0 + 2 && i32(floor(vy1)) == y0 + 1 && i32(floor(vy2)) == y0 + 2) {
            let fx0 = ux0 - f32(x0);
            let fx1 = ux1 - f32(x0 + 1);
            let fx2 = ux2 - f32(x0 + 2);
            let fy0 = vy0 - f32(y0);
            let fy1 = vy1 - f32(y0 + 1);
            let fy2 = vy2 - f32(y0 + 2);
            let t00 = fetch_sub(s, x0 + 0, y0 + 0);
            let t10 = fetch_sub(s, x0 + 1, y0 + 0);
            let t20 = fetch_sub(s, x0 + 2, y0 + 0);
            let t30 = fetch_sub(s, x0 + 3, y0 + 0);
            let t01 = fetch_sub(s, x0 + 0, y0 + 1);
            let t11 = fetch_sub(s, x0 + 1, y0 + 1);
            let t21 = fetch_sub(s, x0 + 2, y0 + 1);
            let t31 = fetch_sub(s, x0 + 3, y0 + 1);
            let t02 = fetch_sub(s, x0 + 0, y0 + 2);
            let t12 = fetch_sub(s, x0 + 1, y0 + 2);
            let t22 = fetch_sub(s, x0 + 2, y0 + 2);
            let t32 = fetch_sub(s, x0 + 3, y0 + 2);
            let t03 = fetch_sub(s, x0 + 0, y0 + 3);
            let t13 = fetch_sub(s, x0 + 1, y0 + 3);
            let t23 = fetch_sub(s, x0 + 2, y0 + 3);
            let t33 = fetch_sub(s, x0 + 3, y0 + 3);
            acc = acc + 1.0 * lerp4(lerp4(unpack4(t00), unpack4(t10), fx0), lerp4(unpack4(t01), unpack4(t11), fx0), fy0);
            acc = acc + 2.0 * lerp4(lerp4(unpack4(t10), unpack4(t20), fx1), lerp4(unpack4(t11), unpack4(t21), fx1), fy0);
            acc = acc + 1.0 * lerp4(lerp4(unpack4(t20), unpack4(t30), fx2), lerp4(unpack4(t21), unpack4(t31), fx2), fy0);
            acc = acc + 2.0 * lerp4(lerp4(unpack4(t01), unpack4(t11), fx0), lerp4(unpack4(t02), unpack4(t12), fx0), fy1);
            acc = acc + 4.0 * lerp4(lerp4(unpack4(t11), unpack4(t21), fx1), lerp4(unpack4(t12), unpack4(t22), fx1), fy1);
            acc = acc + 2.0 * lerp4(lerp4(unpack4(t21), unpack4(t31), fx2), lerp4(unpack4(t22), unpack4(t32), fx2), fy1);
            acc = acc + 1.0 * lerp4(lerp4(unpack4(t02), unpack4(t12), fx0), lerp4(unpack4(t03), unpack4(t13), fx0), fy2);
            acc = acc + 2.0 * lerp4(lerp4(unpack4(t12), unpack4(t22), fx1), lerp4(unpack4(t13), unpack4(t23), fx1), fy2);
            acc = acc + 1.0 * lerp4(lerp4(unpack4(t22), unpack4(t32), fx2), lerp4(unpack4(t23), unpack4(t33), fx2), fy2);
            let o2 = vec4<u32>(clamp(acc / f32(n * n * n * n) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
            return o2.x | (o2.y << 8u) | (o2.z << 16u) | (o2.w << 24u);
        }
        for (var my = 1 - n; my < n; my = my + 1) {  // (as before 23/12: rare, and fewer registers than the loop below)
            for (var mx = 1 - n; mx < n; mx = mx + 1) {
                let w = f32((n - abs(mx)) * (n - abs(my)));
                acc = acc + w * bilinear_sub(s, u + f32(mx), v + f32(my));
            }
        }
        let o3 = vec4<u32>(clamp(acc / f32(n * n * n * n) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
        return o3.x | (o3.y << 8u) | (o3.z << 16u) | (o3.w << 24u);
    }
    // 3x and up: bilinear_sub at each offset, written out: the read to the right of one offset is the left read of the next, kept instead
    // of read again. The same reads and the same sums in the same order; 3x: 60 reads a sample instead of 100, 4x: 112 instead of 196
    // (the boss entries' zoomed copies on an RTX 4090 at 4x: 3.0 -> 2.0 ms, 23/12).
    for (var my = 1 - n; my < n; my = my + 1) {
        let vy = v + f32(my);
        let y0 = i32(floor(vy));
        let fy = vy - f32(y0);
        var kept_x = -2147483647;
        var kept_top = vec4<f32>(0.0);
        var kept_bottom = vec4<f32>(0.0);
        for (var mx = 1 - n; mx < n; mx = mx + 1) {
            let w = f32((n - abs(mx)) * (n - abs(my)));
            let ux = u + f32(mx);
            let x0 = i32(floor(ux));
            let fx = ux - f32(x0);
            var a_top = kept_top;
            var a_bottom = kept_bottom;
            if (x0 != kept_x) {
                a_top = unpack4(fetch_sub(s, x0, y0));
                a_bottom = unpack4(fetch_sub(s, x0, y0 + 1));
            }
            let b_top = unpack4(fetch_sub(s, x0 + 1, y0));
            let b_bottom = unpack4(fetch_sub(s, x0 + 1, y0 + 1));
            kept_x = x0 + 1;
            kept_top = b_top;
            kept_bottom = b_bottom;
            let top = lerp4(a_top, b_top, fx);
            let bottom = lerp4(a_bottom, b_bottom, fx);
            acc = acc + w * lerp4(top, bottom, fy);
        }
    }
    let o = vec4<u32>(clamp(acc / f32(n * n * n * n) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// A texel of an HD texture (2^hd_shift texels for each of the game's): REGION_CLAMP clamps to the HD texels of the game's first and
// last texel; REGION_REPEAT (u & MINU) | MAXU keeps the HD texel's place inside the game's texel (the mask takes the low bits too, the
// fixed bits are shifted). The repeat used to get the clamp's bounds: the low bits were forced to all ones, so every game texel
// showed one HD texel (blocks the size of the game's texels; Kilika's paths and trees).
fn wrap_hd(v: i32, size_log2: u32, m: u32, mn: u32, mx: u32, hd_shift: u32) -> u32 {
    let low = (1u << hd_shift) - 1u;
    if (m == 3u) {
        return u32(wrap_coord(v, 1 << size_log2, m, (mn << hd_shift) | low, mx << hd_shift));
    }
    return u32(wrap_coord(v, 1 << size_log2, m, mn << hd_shift, ((mx + 1u) << hd_shift) - 1u));
}

fn texel_x_hd(s: Setup, xi: i32, hd_shift: u32) -> u32 {
    return wrap_hd(xi, s.tw + hd_shift, mode(s, 24u, 2u), s.minu, s.maxu, hd_shift);
}

fn texel_y_hd(s: Setup, yi: i32, hd_shift: u32) -> u32 {
    return wrap_hd(yi, s.th + hd_shift, mode(s, 26u, 2u), s.minv, s.maxv, hd_shift);
}

fn fetch(s: Setup, xi: i32, yi: i32, k: u32) -> u32 {
    return fetch_at(s, texel_x(s, xi), texel_y(s, yi), k);
}

fn fetch_at(s: Setup, x: u32, y: u32, k: u32) -> u32 {
    if (V_DEC && s.dec != 0xFFFFFFFFu) {
        // plan_decodes (gpu.cpp) gives a decoded texture only to a setup whose clamp or repeat region lies inside it, so x and y stay inside the
        // texture; the bound keeps the index inside the buffer in any case (in place of wgpu's run-time check, PS2_GPU_TRUSTED)
        let hd_shift = (s.dec >> 28u) & 7u;
        let dec_base = s.dec & 0x0FFFFFFFu;
        return decoded[min(dec_base + (y << (s.tw + hd_shift)) + x, arrayLength(&decoded) - 1u)];
    }
    return convert(s, load_texel(addr(s.tf, x, y), k));
}

fn convert(s: Setup, raw: u32) -> u32 {
    switch s.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = s.ta0;
            if (has(s, F_AEM) && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, s);
        }
        case 0x13u, 0x1Bu {
            let e = clut[s.clut * CLUT_ENTRIES + (raw & 255u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[s.clut * CLUT_ENTRIES + (((s.csa & 15u) * 16u + (raw & 15u)) & 511u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        default {
            return raw;
        }
    }
}

// The byte of a 16-bit texel inside its page, as the x part and the y part that add up to the tables' number (g_off16 / g_off16s in gs.cpp:
// blocks of 16x8 texels, 4 across and 8 down, columns of 2 rows; `sw`: PSMCT16S's block order). Checked against every place of the tables.
fn page16_x(x: u32, sw: bool) -> u32 {
    let column = ((x >> 3u) & 1u) | ((x & 1u) << 1u) | ((x & 2u) << 2u) | ((x & 4u) << 2u);
    return (((x >> 4u) & 1u) << 9u) | (((x >> 5u) & 1u) << select(11u, 12u, sw)) | (column << 1u);
}

fn page16_y(y: u32, sw: bool) -> u32 {
    let by = (y >> 3u) & 7u;
    var b = ((by & 1u) << 8u) | ((by & 2u) << 9u) | ((by & 4u) << 10u);
    if (sw) {
        b = ((by & 1u) << 8u) | ((by & 4u) << 8u) | ((by & 2u) << 10u);
    }
    return b | (((y & 7u) >> 1u) << 6u) | ((y & 1u) << 3u);
}

// tap32 for a 16-bit texel at byte `a` of graphics memory (the snapshot when the batch draws over it)
fn tap16(s: Setup, a: u32, k: u32) -> u32 {
    let word = (a & 0x3FFFFFu) >> 2u;
    var raw = 0u;
    if (in_snapshot(word)) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = atomicLoad(&vram[word * SCALE * SCALE + k]);
    }
    return convert(s, (raw >> ((a & 2u) * 8u)) & 0xFFFFu);
}

fn spread_x(x: u32) -> u32 {
    return (x & 1u) | ((x & 6u) << 1u) | ((x & 8u) << 3u) | ((x & 16u) << 4u) | ((x & 32u) << 5u);
}

fn spread_y(y: u32) -> u32 {
    return ((y & 1u) << 1u) | ((y & 6u) << 3u) | ((y & 8u) << 4u) | ((y & 16u) << 5u);
}

// The light above 255 of the sample tap32 reads
fn tap32_over(page: u32, n: u32, k: u32) -> u32 {
    let word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    if (in_snapshot(word)) {
        return scratch[(word - snapshot_lo) * SCALE * SCALE + k + 3u * OVER];
    }
    return atomicLoad(&vram[word * SCALE * SCALE + k + OVER]);
}

fn tap32(s: Setup, page: u32, n: u32, k: u32) -> u32 {
    let word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    var raw = 0u;
    if (in_snapshot(word)) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = atomicLoad(&vram[word * SCALE * SCALE + k]);
    }
    return convert(s, raw & s.tf.mask);
}

// The 2D art of a game (text, icons, menus) is mostly sprites that map one texel to one pixel at the PS2's resolution. Upscaled,
// bilinear filtering spreads every texel edge over SCALE pixels and the text looks soft. With SHARP set (PS2_SHARP_2D), such a
// sprite narrows the blend between two texels to the middle of the step: 1 to two upscaled pixels, 2 to one. Inside a texel the
// colour is the texel's own and the edges stay smooth. A sprite that copies an upscaled picture one to one gets closer to the
// picture's own samples too (plain bilinear blends each with the same sample of the neighbouring pixel).
override SHARP: u32 = 0u;
// A 2D piece drawn as two triangles reads its texture only within the native pixels it covers when upscaled, as a sprite does (shade_at;
// PS2_SCALE_EDGES=0 turns it off)
override EDGE_CLAMP: bool = true;
var<private> sharp_sprite: bool = false;
var<private> upscaled_source: bool = false;
// A large true-colour picture the game keeps in its own memory at the PS2's size and draws one texel to one pixel (Final Fantasy X's
// pause screen: the last frame read back, sent again in 512 x 32 strips each frame; a video frame): upscaled, it is enlarged with a
// smooth blend between its pixels instead of as blocks of SCALE x SCALE, so it looks as soft as on the console's TV and not pixelated.
// Text, icons and menus (paletted or narrow) keep the sharp 2D treatment. PHOTO_SMOOTH = false turns it off.
override PHOTO_SMOOTH: bool = true;
// Lines drawn along their true path at the upscaled samples (shade_at, kind 2); false: whole native pixels, as at 1x.
override SMOOTH_LINES: bool = true;
// A sprite that blends the frame with itself moved a few pixels (kSelfShift, gpu.cpp) moves it by that many samples when upscaled.
override SELF_SHIFT_FINE: bool = true;
// A see-through edge (hair, leaves: blended by its own alpha, with the alpha test only dropping alpha 0) leaves the depth alone where it
// is fainter than SOFT_EDGE_Z (of 128): Final Fantasy X draws its characters before the sky and the sea, which then fill only where the
// depth was not written, so the faint ends of the hair were laid over the clear colour (grey patches round the hair against the sky).
// Now the background is drawn there, as if the faint tips were not in front of it. 0 turns it off.
override SOFT_EDGE_Z: u32 = 64u;
var<private> photo: bool = false;
var<private> photo_lo: vec2<f32> = vec2<f32>(0.0);
var<private> photo_hi: vec2<f32> = vec2<f32>(0.0);

// Upscaled 2D art (text, icons, menus: sprites one texel to one pixel, sharp_sprite) is drawn along the contours of its pictures
// instead of in steps of whole texels (blocks of SCALE x SCALE pixels). Each channel (colour times alpha, and alpha) is read with a
// Catmull-Rom curve through the 4 x 4 texels around the sample, which follows the round shapes of letters, and kept within the four
// texels around it (no ringing). Where those four differ a lot (the edge of a letter, of its shadow, of an icon) the step between them
// is narrowed to about CONTOUR_WIDTH / SCALE of a texel around its middle: the edge is crisp, smooth along curves and diagonals, and
// where the console's anti-aliased texels put it. Gentle steps (gradients, shading inside a picture) keep the smooth curve.
// CONTOUR_2D = false: the SHARP treatment (the blend between two texels narrowed along each axis).
override CONTOUR_2D: bool = true;
override CONTOUR_WIDTH: f32 = 0.8;
var<private> contour_lo: vec2<i32> = vec2<i32>(-1000000);  // the texels the sprite covers: the curve reads no texel past them
var<private> contour_hi: vec2<i32> = vec2<i32>(1000000);
var<private> fine_shape: bool = false;     // squeezed for the wide screen: a step of its own width (sample_contour)
var<private> contour_point: bool = false;  // a paletted piece read without filtering: drawn along its contours too
// big_piece: a 2D piece of 128 texels or more drawn as two triangles with its texture one to one. Final Fantasy X's field backgrounds are
// layers of such pieces (512 x 448) that meet at transparent texels. Filtered, or drawn along their contours, each layer's alpha fades out
// over the half texel past its last opaque texel and its colour darkens toward the clear texels' black, so where two layers meet a dark
// line ran down the picture at 2x and up (in front of the Monster Arena, the Calm Lands). Such a piece is read by sample_layer.
var<private> big_piece: bool = false;

fn paletted_psm(psm: u32) -> bool {
    return psm == 0x13u || psm == 0x14u || psm == 0x1Bu || psm == 0x24u || psm == 0x2Cu;
}

fn premul(c: u32) -> vec4<f32> {
    let v = unpack4(c);
    return vec4<f32>(v.xyz * (v.w / 255.0), v.w);
}

fn catmull(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    return vec4<f32>(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

fn contour_tap(s: Setup, xi: i32, yi: i32, k: u32) -> vec4<f32> {
    let cx = clamp(xi, contour_lo.x, max(contour_lo.x, contour_hi.x));
    let cy = clamp(yi, contour_lo.y, max(contour_lo.y, contour_hi.y));
    return premul(fetch_at(s, texel_x(s, cx), texel_y(s, cy), k));
}

fn sample_contour(s: Setup, x0: i32, y0: i32, fx: f32, fy: f32, k: u32) -> u32 {
    let wx = catmull(fx);
    let wy = catmull(fy);
    var curve = vec4<f32>(0.0);
    var lo = vec4<f32>(1e9);
    var hi = vec4<f32>(-1e9);
    for (var j = 0; j < 4; j = j + 1) {
        var row = vec4<f32>(0.0);
        for (var i = 0; i < 4; i = i + 1) {
            let c = contour_tap(s, x0 - 1 + i, y0 - 1 + j, k);
            row = row + c * wx[i];
            if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
                lo = min(lo, c);
                hi = max(hi, c);
            }
        }
        curve = curve + row * wy[j];
    }
    let span = hi - lo;
    let t = clamp((curve - lo) / max(span, vec4<f32>(1e-3)), vec4<f32>(0.0), vec4<f32>(1.0));
    let w = select(CONTOUR_WIDTH / f32(SCALE), min(0.5, CONTOUR_WIDTH * 1.15 / f32(SCALE)), fine_shape);
    let x = clamp((t - vec4<f32>(0.5 - w)) / (2.0 * w), vec4<f32>(0.0), vec4<f32>(1.0));
    let edge = x * x * (vec4<f32>(3.0) - 2.0 * x);
    // how much of an edge: none below 40 of 255 between the four texels, all from 100 on
    let e = clamp((span - vec4<f32>(40.0)) / 60.0, vec4<f32>(0.0), vec4<f32>(1.0));
    let o = lo + span * mix(t, edge, e);
    let rgb = select(o.xyz * (255.0 / max(o.w, 1e-3)), vec3<f32>(0.0), o.w < 0.5);
    let q = vec4<u32>(clamp(vec4<f32>(rgb, o.w) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return q.x | (q.y << 8u) | (q.z << 16u) | (q.w << 24u);
}

fn sharpen(f: f32) -> f32 {
    return clamp((f - 0.5) * f32(SCALE) * 0.5 * f32(SHARP) + 0.5, 0.0, 1.0);
}

// One sample of an upscaled texture by its position in samples (SCALE per texel each way): the texel, then the sample in it.
fn tap_upscaled(s: Setup, hx: i32, hy: i32) -> u32 {
    let n = i32(SCALE);
    let tx = select(hx / n, (hx - n + 1) / n, hx < 0);
    let ty = select(hy / n, (hy - n + 1) / n, hy < 0);
    return fetch(s, tx, ty, u32(hy - ty * n) * SCALE + u32(hx - tx * n));
}

// Bilinear filtering of a texture the GS drew at the upscaled size (upscaled_source): between its own samples. Filtering between whole
// texels, each read at the sample the target pixel has, put the native pixel grid into copies that are not one to one (Urban
// Reign's knockout trail, a slightly zoomed copy of the last picture laid over the next, showed a mesh of dots and lines).
fn sample_upscaled(s: Setup, uin: f32, vin: f32) -> u32 {
    let u = uin * f32(SCALE) - 0.5;
    let v = vin * f32(SCALE) - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    if (UPSCALED_FAST && s.dec == 0xFFFFFFFFu && s.tpsm <= 1u) {
        // 32-bit colour, as sample's own fast path (tap32): the four reads' texels and samples as tap_upscaled works them out, each
        // column's and row's wrapped texel once, and the page places as sums of an x and a y part instead of four table look-ups.
        // The same reads (the full-screen copies of Final Fantasy X's distortion and glow passes: ~1.5 ms each on an AMD chip inside a
        // Ryzen at 2x, 21/12)
        let n = i32(SCALE);
        let x1 = x0 + 1;
        let y1 = y0 + 1;
        let tx0 = select(x0 / n, (x0 - n + 1) / n, x0 < 0);
        let tx1 = select(x1 / n, (x1 - n + 1) / n, x1 < 0);
        let ty0 = select(y0 / n, (y0 - n + 1) / n, y0 < 0);
        let ty1 = select(y1 / n, (y1 - n + 1) / n, y1 < 0);
        let xa = texel_x(s, tx0);
        let xb = texel_x(s, tx1);
        let ya = texel_y(s, ty0);
        let yb = texel_y(s, ty1);
        let pxa = (xa >> 6u) * 8192u + s.tf.base;
        let pxb = (xb >> 6u) * 8192u + s.tf.base;
        let pya = (ya >> 5u) * s.tf.per_row * 8192u;
        let pyb = (yb >> 5u) * s.tf.per_row * 8192u;
        let nxa = spread_x(xa);
        let nxb = spread_x(xb);
        let nya = spread_y(ya);
        let nyb = spread_y(yb);
        let ka = u32(x0 - tx0 * n);
        let kb = u32(x1 - tx1 * n);
        let ra = u32(y0 - ty0 * n) * SCALE;
        let rb = u32(y1 - ty1 * n) * SCALE;
        if (OVER != 0u) {
            tap_over = over_mix(tap32_over(pxa + pya, nxa | nya, ra + ka), tap32_over(pxb + pya, nxb | nya, ra + kb), tap32_over(pxa + pyb, nxa | nyb, rb + ka),
                                tap32_over(pxb + pyb, nxb | nyb, rb + kb), u - f32(x0), v - f32(y0));
        }
        return blend4(tap32(s, pxa + pya, nxa | nya, ra + ka), tap32(s, pxb + pya, nxb | nya, ra + kb), tap32(s, pxa + pyb, nxa | nyb, rb + ka),
                      tap32(s, pxb + pyb, nxb | nyb, rb + kb), u - f32(x0), v - f32(y0));
    }
    if (UPSCALED_FAST && s.dec == 0xFFFFFFFFu && (s.tpsm == 0x02u || s.tpsm == 0x0Au)) {
        // 16-bit colour (the boss entries' "X" lines read a 16-bit copy of the picture), the same way: a page is 64x64 texels and the byte
        // of a texel in it is a sum of an x part and a y part (page16_x / page16_y: the tables' numbers, build_tables in gs.cpp)
        let n = i32(SCALE);
        let x1 = x0 + 1;
        let y1 = y0 + 1;
        let tx0 = select(x0 / n, (x0 - n + 1) / n, x0 < 0);
        let tx1 = select(x1 / n, (x1 - n + 1) / n, x1 < 0);
        let ty0 = select(y0 / n, (y0 - n + 1) / n, y0 < 0);
        let ty1 = select(y1 / n, (y1 - n + 1) / n, y1 < 0);
        let xa = texel_x(s, tx0);
        let xb = texel_x(s, tx1);
        let ya = texel_y(s, ty0);
        let yb = texel_y(s, ty1);
        let sw = s.tpsm == 0x0Au;
        let pxa = (xa >> 6u) * 8192u + s.tf.base + page16_x(xa, sw);
        let pxb = (xb >> 6u) * 8192u + s.tf.base + page16_x(xb, sw);
        let pya = (ya >> 6u) * s.tf.per_row * 8192u + page16_y(ya, sw);
        let pyb = (yb >> 6u) * s.tf.per_row * 8192u + page16_y(yb, sw);
        let ka = u32(x0 - tx0 * n);
        let kb = u32(x1 - tx1 * n);
        let ra = u32(y0 - ty0 * n) * SCALE;
        let rb = u32(y1 - ty1 * n) * SCALE;
        return blend4(tap16(s, pxa + pya, ra + ka), tap16(s, pxb + pya, ra + kb), tap16(s, pxa + pyb, rb + ka), tap16(s, pxb + pyb, rb + kb), u - f32(x0), v - f32(y0));
    }
    return blend4(tap_upscaled(s, x0, y0), tap_upscaled(s, x0 + 1, y0), tap_upscaled(s, x0, y0 + 1), tap_upscaled(s, x0 + 1, y0 + 1), u - f32(x0), v - f32(y0));
}
// UPSCALED_FAST = false: the bilinear reads of an upscaled picture go through fetch as before (PS2_UPSCALED_FAST=0; the comparison of 21/12)
override UPSCALED_FAST: bool = true;

// Versions of the draw program for a batch that has none of some shapes (gpu.cpp raster_variant, 21/12): a false one takes that code
// out, and the batch runs exactly the code it ran before, in a program the graphics chip runs faster (on the AMD chip inside a Ryzen at
// 2x a screen clear took 0.68 ms in a program without the texture code against 1.9 ms: the code that never runs still holds the chip's
// registers). Each is false only when the processor has seen that no shape of the batch can need it. Batches with a mipmap table have
// their versions too (Final Fantasy X's full-screen copies have one: -24% on the AMD chip inside a Ryzen at 2x, 21/12).
override V_TEX: bool = true;          // some shape has a texture
override V_SPRITE_TEX: bool = true;   // a textured sprite (2D art one to one, copies of pictures, photos)
override V_TRI_2D: bool = true;       // a textured triangle with fixed-point texture coordinates (2D pieces drawn as triangles)
override V_CELL: bool = true;         // a textured, blended triangle (cells of a sheet: fog, clouds, skies)
override V_DEC: bool = true;          // a setup with a decoded or HD texture
override V_UPSCALED: bool = true;     // a shape whose texture is an upscaled picture the GS drew
override V_TRI: bool = true;          // a triangle (shade_at's code for the other shapes is left out of a batch of sprites)
override V_LINE: bool = true;         // a line or a point
override V_SPRITE: bool = true;       // a sprite
// LAYER_ONLY: every shape of the batch is half of a big 2D piece drawn one to one (big_piece: the layers of Final Fantasy X's painted backgrounds;
// gpu.cpp layer_half tells): the code for every other kind of shape and of texture read is left out, and what big_piece tests is known.
override LAYER_ONLY: bool = false;
// ADD_ONLY: a batch whose shapes only add light to a 24-bit picture (gpu.cpp only_adds). plot sums what the shapes give in add_sum, without
// reading or writing the picture, and raster adds the sum to it once (add_end): the picture ends the same whatever the order, so the shapes of a
// long list are shared among workgroups that draw the same tile at the same time.
override ADD_ONLY: bool = false;
var<private> add_sum: vec3<i32> = vec3<i32>(0);
var<private> add_over: vec3<i32> = vec3<i32>(0);
fn add_end(l: Loc, k: u32) {
    let sum = vec3<u32>(min(add_sum, vec3<i32>(255)));
    if (all(sum == vec3<u32>(0u)) && (OVER == 0u || all(add_over == vec3<i32>(0)))) {
        return;
    }
    var lost = add_over;
    let w = l.word * SCALE * SCALE + k;
    var old = atomicLoad(&vram[w]);
    loop {
        let c = min(vec3<u32>(old & 0xFFu, (old >> 8u) & 0xFFu, (old >> 16u) & 0xFFu) + sum, vec3<u32>(255u));
        let now = (old & 0xFF000000u) | c.x | (c.y << 8u) | (c.z << 16u);
        if (OVER != 0u) {
            lost = add_over + add_sum + vec3<i32>(vec3<u32>(old & 0xFFu, (old >> 8u) & 0xFFu, (old >> 16u) & 0xFFu)) - vec3<i32>(c);
        }
        if (now == old) {
            break;
        }
        let r = atomicCompareExchangeWeak(&vram[w], old, now);
        if (r.exchanged) {
            break;
        }
        old = r.old_value;
    }
    if (OVER != 0u && any(lost > vec3<i32>(0))) {
        var was = atomicLoad(&vram[w + OVER]);
        loop {
            let to = over_pack(over_open(was) + lost);
            if (to == was) {
                break;
            }
            let r = atomicCompareExchangeWeak(&vram[w + OVER], was, to);
            if (r.exchanged) {
                break;
            }
            was = r.old_value;
        }
    }
}

// A nearest read takes the texel under the sample: floor(u). A 2D piece drawn one texel to one pixel puts its samples exactly on texel
// edges (u = 100.0), and the texture position comes from sums and a division, so a card that rounds a little lower (AMD on Linux, both
// Vulkan and Direct3D 12, Tiago 20/12) got 99.9999 and read the texel before it: in Final Fantasy X's screen-distortion passes (after the
// boy stops time, going down in Zanarkand) whole rows were read from the row above, steps along every edge. NEAREST_EPS (in texels; the
// samples of an upscaled picture count as texels there) is added before the floor, so an exact edge reads the same texel on every card.
// It stays below the 1/16-texel steps of the GS's own coordinates. PS2_NEAREST_EPS=<texels> (tests; a negative value rounds like the AMD).
override NEAREST_EPS: f32 = 0.001953125;
fn nearest(v: f32) -> i32 {
    return i32(floor(v + NEAREST_EPS));
}

// CELL_CLAMP = false turns the cell clamp of triangles off (see shade_at).
override CELL_CLAMP: bool = true;
// CELL_COVER = false: a cell keeps its reads inside the cell (sample) but its border edges are covered sample by sample, not at the
// console pixel's centre (the centre rule left a gap beside a neighbour that is not a cell: a bright line in Zanarkand's sky, 19/12).
override CELL_COVER: bool = false;
// LAYER_2D (PS2_LAYER_2D=0 turns it off): a 2D piece of 128 texels or more drawn one to one is read as a layer of a background
// (big_piece, sample_layer) and not along its contours.
override LAYER_2D: bool = true;
// Textures far away (2026-12-20, PS2_MIN_FILTER=1, off by default): Final Fantasy X reads no mipmaps, so a texture seen small (a floor
// running off into the distance, the airship's deck) skips texels between samples and its pattern swims and shimmers. With MIN_FILTER a
// bilinear perspective texture whose texels are smaller than the sample (more than one texel between neighbouring samples) is read at
// four places spread over the sample's footprint and their colours averaged (the alpha stays that of one read). shade_at works out the
// footprint from the triangle (tex_dx, tex_dy: the texture coordinates' change from one sample to the next, across and down).
override MIN_FILTER: bool = false;
var<private> min_ok: bool = false;
var<private> tex_dx: vec2<f32> = vec2<f32>(0.0);
var<private> tex_dy: vec2<f32> = vec2<f32>(0.0);
var<private> cell: bool = false;
var<private> cell_lo: vec2<f32> = vec2<f32>(0.0);
var<private> cell_hi: vec2<f32> = vec2<f32>(0.0);
// it is a piece of a sheet that has a picture in HD (piece_cell): read half a texel inside, with or without the filter
var<private> cell_deep: bool = false;
// which of the triangle's edges (bit n: the edge opposite corner n) lies along the cell's border, in the texture
var<private> cell_edges: u32 = 0u;

// The texels of a triangle's three corners (fixed point, or s/q and t/q): when they all sit on whole texels of a 16-texel grid and the
// box is at least 64 texels each way, the triangle's reads are kept inside that box (cell, sample). (Smaller cells are the walls and rocks
// of the world, and a band of sky 48 texels high sits beside an unblended sky: the console-centre rule there drew a line, 2026-12-18.)
fn cell_clamp(s: Setup, t0: vec4<f32>, t1: vec4<f32>, t2: vec4<f32>) {
    _ = cell_box(s, t0, t1, t2);
}

// The same for a piece of the wide screen's HUD whose sheet has a picture in HD: lo and hi are its first texel and the one after its last. That picture was made of the whole sheet,
// so at the piece's edge there is some of its neighbour in it, and the samples there read half a texel past it: thin dark lines under each row of Final Fantasy X's menus (27/12)
fn piece_cell(lo: vec2<f32>, hi: vec2<f32>) {
    cell = true;
    cell_deep = true;
    cell_lo = lo;
    cell_hi = max(hi, lo + vec2<f32>(1.0));
}

fn on_border(a: vec2<f32>, b: vec2<f32>, lo: vec2<f32>, hi: vec2<f32>) -> bool {
    let ra = round(a);
    let rb = round(b);
    return (ra.x == rb.x && (ra.x == lo.x || ra.x == hi.x)) || (ra.y == rb.y && (ra.y == lo.y || ra.y == hi.y));
}

fn cell_box(s: Setup, t0: vec4<f32>, t1: vec4<f32>, t2: vec4<f32>) -> bool {
    var e0: vec2<f32>;
    var e1: vec2<f32>;
    var e2: vec2<f32>;
    if (has(s, F_FST)) {
        e0 = t0.xy / 16.0;
        e1 = t1.xy / 16.0;
        e2 = t2.xy / 16.0;
    } else {
        if (t0.z == 0.0 || t1.z == 0.0 || t2.z == 0.0) {
            return false;
        }
        let size = vec2<f32>(f32(1u << s.tw), f32(1u << s.th));
        e0 = t0.xy / t0.z * size;
        e1 = t1.xy / t1.z * size;
        e2 = t2.xy / t2.z * size;
    }
    let lo = min(e0, min(e1, e2));
    let hi = max(e0, max(e1, e2));
    let rl = round(lo / 16.0) * 16.0;
    let rh = round(hi / 16.0) * 16.0;
    let near = vec2<f32>(0.02);
    let whole = all(abs(e0 - round(e0)) < near) && all(abs(e1 - round(e1)) < near) && all(abs(e2 - round(e2)) < near);
    if (whole && all(abs(lo - rl) < near) && all(abs(hi - rh) < near) && all(rh - rl >= vec2<f32>(64.0))) {
        cell = true;
        cell_lo = rl;
        cell_hi = rh;
        cell_edges = select(0u, 1u, on_border(e1, e2, rl, rh)) | select(0u, 2u, on_border(e2, e0, rl, rh)) | select(0u, 4u, on_border(e0, e1, rl, rh));
        return true;
    }
    return false;
}

fn sample(s: Setup, uin_raw: f32, vin_raw: f32, k: u32) -> u32 {
    var uin = uin_raw;
    var vin = vin_raw;
    if (cell) {  // a cell of a sheet (cell_clamp): nearest reads stay on its texels, bilinear ones blend only between them
        let deep = cell_deep || has(s, F_BILINEAR);
        let inset = select(0.004, 0.5, deep);  // (more than NEAREST_EPS: the last texel of the cell)
        uin = clamp(uin, cell_lo.x + select(0.0, 0.5, deep), cell_hi.x - inset);
        vin = clamp(vin, cell_lo.y + select(0.0, 0.5, deep), cell_hi.y - inset);
    }
    if (rt_copy) {
        return sample_scaled(s, uin, vin);
    }
    if (V_DEC && s.dec != 0xFFFFFFFFu) {
        let hd_shift = (s.dec >> 28u) & 7u;
        if (hd_shift > 0u) {
            let scale_f = f32(1u << hd_shift);
            let uhd = uin * scale_f;
            let vhd = vin * scale_f;
            if (!has(s, F_BILINEAR)) {
                return fetch_at(s, texel_x_hd(s, nearest(uhd), hd_shift), texel_y_hd(s, nearest(vhd), hd_shift), k);
            }
            let u = uhd - 0.5;
            let v = vhd - 0.5;
            let x0 = i32(floor(u));
            let y0 = i32(floor(v));
            let xa = texel_x_hd(s, x0, hd_shift);
            let xb = texel_x_hd(s, x0 + 1, hd_shift);
            let ya = texel_y_hd(s, y0, hd_shift);
            let yb = texel_y_hd(s, y0 + 1, hd_shift);
            return blend4(fetch_at(s, xa, ya, k), fetch_at(s, xb, ya, k), fetch_at(s, xa, yb, k), fetch_at(s, xb, yb, k), u - f32(x0), v - f32(y0));
        }
    }
    let contour = sharp_sprite && CONTOUR_2D && !upscaled_source && !photo && (has(s, F_BILINEAR) || contour_point);
    if (!has(s, F_BILINEAR) && !photo && !contour) {
        if (OVER != 0u && upscaled_source && s.dec == 0xFFFFFFFFu && s.tpsm <= 1u) {
            let x = texel_x(s, nearest(uin));
            let y = texel_y(s, nearest(vin));
            tap_over = over_open(tap32_over((x >> 6u) * 8192u + s.tf.base + (y >> 5u) * s.tf.per_row * 8192u, spread_x(x) | spread_y(y), k));
        }
        return fetch(s, nearest(uin), nearest(vin), k);
    }
    if (SCALE > 1u && upscaled_source) {
        return sample_upscaled(s, uin, vin);
    }
    var ub = uin;
    var vb = vin;
    if (photo) {  // blend only between the texels the sprite covers: a strip must not reach into the rows of the next one
        ub = clamp(uin, photo_lo.x + 0.5, max(photo_lo.x + 0.5, photo_hi.x - 0.5));
        vb = clamp(vin, photo_lo.y + 0.5, max(photo_lo.y + 0.5, photo_hi.y - 0.5));
    }
    let u = ub - 0.5;
    let v = vb - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    var fx = u - f32(x0);
    var fy = v - f32(y0);
    if (contour) {
        return sample_contour(s, x0, y0, fx, fy, k);
    }
    if (sharp_sprite) {
        fx = sharpen(fx);
        fy = sharpen(fy);
    }
    let xa = texel_x(s, x0);
    let xb = texel_x(s, x0 + 1);
    let ya = texel_y(s, y0);
    let yb = texel_y(s, y0 + 1);
    if (s.dec == 0xFFFFFFFFu && s.tpsm <= 1u) {
        // 32-bit colour: the page position and the position inside the page are separate sums of the x and the y part
        let pxa = (xa >> 6u) * 8192u + s.tf.base;
        let pxb = (xb >> 6u) * 8192u + s.tf.base;
        let pya = (ya >> 5u) * s.tf.per_row * 8192u;
        let pyb = (yb >> 5u) * s.tf.per_row * 8192u;
        let nxa = spread_x(xa);
        let nxb = spread_x(xb);
        let nya = spread_y(ya);
        let nyb = spread_y(yb);
        return blend4(tap32(s, pxa + pya, nxa | nya, k), tap32(s, pxb + pya, nxb | nya, k), tap32(s, pxa + pyb, nxa | nyb, k), tap32(s, pxb + pyb, nxb | nyb, k), fx, fy);
    }
    return blend4(fetch_at(s, xa, ya, k), fetch_at(s, xb, ya, k), fetch_at(s, xa, yb, k), fetch_at(s, xb, yb, k), fx, fy);
}

// Mip level n of the texture as a setup of its own (raster.cpp, level_setup): its base pointer and buffer width from the table, its size
// (TW and TH shifted by the level, at least one texel), the region of the clamp modes 2 and 3 shifted the same way, never the decoded copy.
fn level_setup(s: Setup, n: u32) -> Setup {
    var l = s;
    let w = data[s.mip_at + n];
    let bp = w & 0x3FFFu;
    let bw = (w >> 14u) & 0x3Fu;
    l.tbp = bp;
    l.tbw = bw;
    l.tf.base = bp * 256u;
    l.tf.per_row = max(1u, (bw * 64u) >> (s.tf.bits & 15u));
    l.tw = select(0u, s.tw - n, s.tw > n);
    l.th = select(0u, s.th - n, s.th > n);
    l.minu = s.minu >> n;
    l.maxu = s.maxu >> n;
    l.minv = s.minv >> n;
    l.maxv = s.maxv >> n;
    l.dec = 0xFFFFFFFFu;
    return l;
}

fn blend_levels(a: u32, b: u32, f: f32) -> u32 {
    let x = vec4<f32>(vec4<u32>(a & 0xFFu, (a >> 8u) & 0xFFu, (a >> 16u) & 0xFFu, a >> 24u));
    let y = vec4<f32>(vec4<u32>(b & 0xFFu, (b >> 8u) & 0xFFu, (b >> 16u) & 0xFFu, b >> 24u));
    let o = vec4<u32>(clamp(x + (y - x) * f + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// Whether a setup's pixels can read a mip level above 0 (as mip_top_of in gpu.cpp): MXL > 0, a *_MIPMAP_* reduction filter, and with LCM = 1 a
// K above 0. A setup whose mipmap words only give reduction a filter of its own (MMIN 0 or 1, or MXL 0) reads level 0 like any other, and
// sprites keep the console-centre sampling of `point` (shade_at): Digital Devil Saga squeezes a 384-line picture into 160 lines with LCM = 1,
// K = 0, MMAG bilinear, MMIN nearest (so always MMAG, level 0), and without that sampling the finer rows of the last line blended in texture
// row 384, memory past the picture (a line along the bottom of its movies at 2x and 3x).
fn mip_levels(s: Setup) -> bool {
    if (!HAS_MIP || s.mip == 0u) {
        return false;
    }
    let mxl = (s.mip >> 1u) & 7u;
    let mmin = (s.mip >> 5u) & 7u;
    if (mxl == 0u || mmin < 2u) {
        return false;
    }
    if ((s.mip & 1u) != 0u) {
        return bitcast<i32>(((s.mip >> 16u) & 0xFFFu) << 20u) > 0;
    }
    return true;
}

struct Pick {
    level: u32,
    frac: f32,
    linear: u32,
}

// The GS's level of detail (GS User's Manual, TEX1; raster.cpp, pick_level): LOD = K with LCM = 1, else (log2(1/|Q|) << L) + K, K a signed
// 7.4 number. LOD <= 0 magnifies (MMAG, level 0); LOD > 0 reduces (MMIN): *_MIPMAP_NEAREST take the level nearest to LOD, *_MIPMAP_LINEAR
// blend the two levels around it by its fraction, never past MXL; NEAREST_* / LINEAR_* is the filter inside a level. Only the choice: the
// sampling stays in one place in plot(), because every copy of sample() makes the program longer to translate (FXC took minutes with six).
fn mip_pick(s: Setup, q: f32) -> Pick {
    let lk = f32(bitcast<i32>(((s.mip >> 16u) & 0xFFFu) << 20u) >> 20u) / 16.0;
    var lod = lk;
    if ((s.mip & 1u) == 0u) {
        lod = log2(1.0 / abs(q)) * f32(1u << ((s.mip >> 8u) & 3u)) + lk;
    }
    let mxl = (s.mip >> 1u) & 7u;
    let mmin = (s.mip >> 5u) & 7u;
    if (!(lod > 0.0)) {
        return Pick(0u, 0.0, (s.mip >> 4u) & 1u);
    }
    if (mmin < 2u) {
        return Pick(0u, 0.0, mmin & 1u);
    }
    let linear = select(0u, 1u, mmin >= 4u);
    if (mxl == 0u) {
        return Pick(0u, 0.0, linear);
    }
    if ((mmin & 1u) == 0u) {
        return Pick(u32(min(floor(lod + 0.5), f32(mxl))), 0.0, linear);
    }
    let whole = floor(lod);
    if (whole >= f32(mxl)) {
        return Pick(mxl, 0.0, linear);
    }
    return Pick(u32(whole), lod - whole, linear);
}

fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
    let a = vec4<f32>(vec4<u32>(c00 & 0xFFu, (c00 >> 8u) & 0xFFu, (c00 >> 16u) & 0xFFu, c00 >> 24u));
    let b = vec4<f32>(vec4<u32>(c10 & 0xFFu, (c10 >> 8u) & 0xFFu, (c10 >> 16u) & 0xFFu, c10 >> 24u));
    let c = vec4<f32>(vec4<u32>(c01 & 0xFFu, (c01 >> 8u) & 0xFFu, (c01 >> 16u) & 0xFFu, c01 >> 24u));
    let d = vec4<f32>(vec4<u32>(c11 & 0xFFu, (c11 >> 8u) & 0xFFu, (c11 >> 16u) & 0xFFu, c11 >> 24u));
    let top = lerp4(a, b, fx);
    let bottom = lerp4(c, d, fx);
    let o = vec4<u32>(clamp(lerp4(top, bottom, fy) + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// (see big_piece) A sample of a layer of a background: the alpha of the texel under the sample, as the console (which reads that one
// texel) has it, and the colour blended only between the texels that show, weighted by their alpha, so a texel at the edge of a layer keeps
// its colour and is not darkened by the clear texels past it. Inside the layer it is the bilinear blend.
// LAYER_EDGES: the edge of a layer cut out of its texture follows the outline's own line instead of the texels' stairs (blocks of SCALE x
// SCALE pixels). The alpha is read over the 4 x 4 texels round the sample with a cubic B-spline, which turns stairs into a slope. The outline
// is where that curve is halfway between the least and the most alpha of those texels: the console's faded border texels say where in the
// texel the edge is, instead of being drawn as a row of faint blocks. A layer is whole up to that line and gone just outside it. Final Fantasy
// X's backgrounds are layers that meet at transparent texels, each one's curve is the other's upside down (the weights add up to one), so both
// are whole at the line where they meet and nothing shows through (the dark lines that faded edges gave, see big_piece). Alpha that changes
// slowly (clouds, fog, light: less than about half of it within the 4 x 4) stays as it is, and only samples whose four nearest texels differ
// in alpha read the 16. (24/12: the stadium's crowd, the airship on the field, statues and railings.) PS2_LAYER_EDGES=0 turns it off.
override LAYER_EDGES: bool = true;
fn spline(f: f32) -> vec4<f32> {
    let g = 1.0 - f;
    return vec4<f32>(g * g * g, 3.0 * f * f * f - 6.0 * f * f + 4.0, 3.0 * g * g * g - 6.0 * g * g + 4.0, f * f * f) / 6.0;
}
fn layer_alpha(s: Setup, u_in: f32, v_in: f32, k: u32, near: u32) -> u32 {
    let u = u_in + 0.5 / f32(SCALE) - 0.5;   // the middle of the sample
    let v = v_in + 0.5 / f32(SCALE) - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let wx = spline(u - f32(x0));
    let wy = spline(v - f32(y0));
    var curve = 0.0;
    var lo = 255u;
    var hi = 0u;
    for (var j = 0; j < 4; j = j + 1) {
        for (var i = 0; i < 4; i = i + 1) {
            let a = fetch(s, x0 - 1 + i, y0 - 1 + j, k) >> 24u;
            curve = curve + wx[i] * wy[j] * f32(a);
            lo = min(lo, a);
            hi = max(hi, a);
        }
    }
    if (hi - lo <= 48u) {
        return near;
    }
    let range = f32(hi - lo);
    let whole = f32(lo) + range * clamp((curve - f32(lo)) / range * 5.0 - 1.5, 0.0, 1.0);   // from 0.3 to 0.5 of the step
    return u32(mix(f32(near), whole, min((range - 48.0) / 32.0, 1.0)) + 0.5);
}
fn sample_layer(s: Setup, u_in: f32, v_in: f32, k: u32) -> u32 {
    let u = u_in - 0.5;
    let v = v_in - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    let t = array<u32, 4>(fetch(s, x0, y0, k), fetch(s, x0 + 1, y0, k), fetch(s, x0, y0 + 1, k), fetch(s, x0 + 1, y0 + 1, k));
    let w = array<f32, 4>((1.0 - fx) * (1.0 - fy), fx * (1.0 - fy), (1.0 - fx) * fy, fx * fy);
    // the texel under the sample: one of the four read above but at the very edge of the nudge (the same read, so the same value)
    let nx = nearest(u_in);
    let ny = nearest(v_in);
    var near = 0u;
    if (nx == x0 && ny == y0) {
        near = t[0];
    } else if (nx == x0 + 1 && ny == y0) {
        near = t[1];
    } else if (nx == x0 && ny == y0 + 1) {
        near = t[2];
    } else if (nx == x0 + 1 && ny == y0 + 1) {
        near = t[3];
    } else {
        near = fetch(s, nx, ny, k);
    }
    var sum = vec3<f32>(0.0);
    var weight = 0.0;
    for (var i = 0u; i < 4u; i++) {
        let wa = w[i] * f32(t[i] >> 24u);
        sum += wa * vec3<f32>(vec3<u32>(t[i] & 0xFFu, (t[i] >> 8u) & 0xFFu, (t[i] >> 16u) & 0xFFu));
        weight += wa;
    }
    if (weight <= 0.0) {
        return near;
    }
    let o = vec3<u32>(clamp(sum / weight + vec3<f32>(0.5), vec3<f32>(0.0), vec3<f32>(255.0)));
    var alpha = near >> 24u;
    if (LAYER_EDGES && SCALE > 1u) {
        let a = vec4<u32>(t[0], t[1], t[2], t[3]) >> vec4<u32>(24u);
        let lo = min(min(a.x, a.y), min(a.z, a.w));
        let hi = max(max(a.x, a.y), max(a.z, a.w));
        if (hi - lo >= 16u) {   // (gentle steps, inside a picture, stay as they are)
            alpha = layer_alpha(s, u_in, v_in, k, alpha);
        }
    }
    return o.x | (o.y << 8u) | (o.z << 16u) | (alpha << 24u);
}

fn read_frame(s: Setup, l: Loc, k: u32) -> u32 {
    let raw = load_at(l, k);
    switch s.fpsm {
        case 0x01u {
            return raw | 0x80000000u;
        }
        case 0x02u, 0x0Au {
            var a = 0u;
            if ((raw & 0x8000u) != 0u) {
                a = 0x80000000u;
            }
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
        }
        default {
            return raw;
        }
    }
}

fn pack16(v: u32) -> u32 {
    var a = 0u;
    if ((v & 0x80000000u) != 0u) {
        a = 0x8000u;
    }
    return ((v >> 3u) & 0x1Fu) | (((v >> 11u) & 0x1Fu) << 5u) | (((v >> 19u) & 0x1Fu) << 10u) | a;
}

fn write_frame(s: Setup, l: Loc, k: u32, c: u32, mask: u32) {
    switch s.fpsm {
        case 0x02u, 0x0Au {
            let old = load_at(l, k);
            var m16 = pack16(mask);
            if ((mask & 0x80000000u) != 0u) {
                m16 = m16 | 0x8000u;
            }
            store_diff(l, k, old, (pack16(c) & ~m16) | (old & m16));
        }
        case 0x01u {
            let l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            let old = load_at(l32, k);
            let m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (old & m));
        }
        default {
            if (l.mask != 0xFFFFFFFFu) {
                let old = load_at(l, k);
                store_diff(l, k, old, (c & ~mask) | (old & mask));
                return;
            }
            var v = c;
            if (mask != 0u) {
                let old = load_at(l, k);
                v = (c & ~mask) | (old & mask);
            }
            store(l, k, v);
        }
    }
}

// EARLY_READS (21/12): plot reads the words of the frame and of the depth under its sample once, as early as it may, and works
// out from that one read everything the reads further on gave: the colour under the sample (DATE, blending), the bits a write
// keeps (masks, 24- and 16-bit formats) and the depth's other bits. Before, each was its own trip to memory, one after the other at
// the end of every sample (on the AMD chip inside a Ryzen at 2x a full-screen copy took 1.3 ms less without its depth write, 21/12),
// and the frame's word is now read before the texture, so that the two trips overlap. The same values: only this sample's thread
// writes these words while it draws (the neighbours' bits of a shared word are left to their atomic flips, as before), and the one
// write between the two reads, the colour's, is read again when the depth shares its word. PS2_GS_EARLY_READS=0: as before.
override EARLY_READS: bool = true;
override SCAN_HALF: bool = true;   // (see plot: what is drawn on every other line)

// read_frame from the frame's whole word as plot read it
fn frame_value(s: Setup, l: Loc, word: u32) -> u32 {
    let raw = (word >> l.shift) & l.mask;
    switch s.fpsm {
        case 0x01u {
            return raw | 0x80000000u;
        }
        case 0x02u, 0x0Au {
            var a = 0u;
            if ((raw & 0x8000u) != 0u) {
                a = 0x80000000u;
            }
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
        }
        default {
            return raw;
        }
    }
}

// Whether write_frame or blending reads the frame (DATE reads it before): plot reads its word early only then, as before
fn frame_read_needed(s: Setup, l: Loc) -> bool {
    return has(s, F_ABE) || has(s, F_ATE) || s.fbmsk != 0u || s.fpsm != 0u || l.mask != 0xFFFFFFFFu;
}

// write_frame with the frame's whole word as plot read it
fn write_frame_word(s: Setup, l: Loc, k: u32, c: u32, mask: u32, word: u32) {
    switch s.fpsm {
        case 0x02u, 0x0Au {
            let old = (word >> l.shift) & l.mask;
            var m16 = pack16(mask);
            if ((mask & 0x80000000u) != 0u) {
                m16 = m16 | 0x8000u;
            }
            store_diff(l, k, old, (pack16(c) & ~m16) | (old & m16));
        }
        case 0x01u {
            let l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            let m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (word & m));
        }
        default {
            if (l.mask != 0xFFFFFFFFu) {
                let old = (word >> l.shift) & l.mask;
                store_diff(l, k, old, (c & ~mask) | (old & mask));
                return;
            }
            var v = c;
            if (mask != 0u) {
                let old = (word >> l.shift) & l.mask;
                v = (c & ~mask) | (old & mask);
            }
            store(l, k, v);
        }
    }
}

struct Attr {
    r: f32,
    g: f32,
    b: f32,
    a: f32,
    s: f32,
    t: f32,
    q: f32,
    f: f32,
    z: u32,
}

// The frame and depth places of this thread's pixel for the current set-up (raster, worked out again only when the set-up changes): they
// depend on nothing else, and working them out for every shape cost two table reads, each a trip to memory before the pixel's own.
var<private> pix_fl: Loc;
var<private> pix_zl: Loc;

// What is drawn on every other line (see plot): the colour under the first of these shapes (bit 31: there is one) and what the lines they are drawn on hold by now
var<private> half_under: u32 = 0u;
var<private> half_lines: u32 = 0u;

fn plot(s: Setup, x: i32, y: i32, k: u32, at: Attr) {
    if (x < s.scax0 || x > s.scax1 || y < s.scay0 || y > s.scay1) {
        return;
    }
    let scanmsk = mode(s, 28u, 2u);
    // Drawn on every other line of the console's picture (Final Fantasy X's large shadows in battle: the whole monster laid flat on the ground, its shapes one over another): a television mixed the
    // two lines, a screen shows stripes. Upscaled, each point shows that mix: half what was there before the first of the shapes, half what all of them make of it.
    let half_strength = SCAN_HALF && SCALE > 1u && scanmsk >= 2u && has(s, F_ABE);
    if (!half_strength && scanmsk == 2u && (y & 1) == 0) {
        return;
    }
    if (!half_strength && scanmsk == 3u && (y & 1) != 0) {
        return;
    }
    let ux = u32(x);
    let uy = u32(y);
    let z = min(at.z, s.zmax);
    let fl = pix_fl;
    var zl = Loc(0u, 0u, 0u);
    var fb_word = 0u;   // EARLY_READS: the frame's and the depth's words under the sample, once read
    var fb_read = false;
    var z_word = 0u;
    var z_read = false;

    var dst = 0u;
    var have_dst = false;
    if (has(s, F_DATE)) {
        if (EARLY_READS) {
            fb_word = atomicLoad(&vram[fl.word * SCALE * SCALE + k]);
            fb_read = true;
            dst = frame_value(s, fl, fb_word);
        } else {
            dst = read_frame(s, fl, k);
        }
        have_dst = true;
        if (((dst & 0x80000000u) != 0u) != has(s, F_DATM)) {
            return;
        }
    }

    let zte = has(s, F_ZTE);
    if (zte) {
        let ztst = mode(s, 8u, 2u);
        if (ztst == 0u) {
            return;
        }
        zl = pix_zl;
        if (EARLY_READS && (ztst != 1u || (!has(s, F_ZMSK) && zl.mask != 0xFFFFFFFFu))) {
            z_word = atomicLoad(&vram[zl.word * SCALE * SCALE + k]);
            z_read = true;
        }
        if (ztst != 1u) {
            var old = 0u;
            if (EARLY_READS) {
                old = (z_word >> zl.shift) & zl.mask;
            } else {
                old = load_at(zl, k);
            }
            old = old & s.zmax;
            if ((ztst == 2u && z < old) || (ztst == 3u && z <= old)) {
                return;
            }
        }
    }
    if (EARLY_READS && !fb_read && !ADD_ONLY && frame_read_needed(s, fl)) {  // (before the texture's reads: the trips overlap)
        fb_word = atomicLoad(&vram[fl.word * SCALE * SCALE + k]);
        fb_read = true;
    }

    var r = i32(at.r);
    var g = i32(at.g);
    var b = i32(at.b);
    var a = i32(at.a);
    var over = vec3<i32>(0);   // the light of the shape above 255 (OVER)
    tap_over = vec3<i32>(0);
    if (V_TEX && has(s, F_TME)) {
        var u: f32;
        var v: f32;
        var q = 1.0;
        var nu = 0.0;
        var nv = 0.0;
        if (has(s, F_FST)) {
            u = at.s / 16.0;
            v = at.t / 16.0;
        } else {
            q = at.q;
            if (q == 0.0) {
                q = 1.0;
            }
            nu = at.s / q;
            nv = at.t / q;
            u = nu * f32(1u << s.tw);
            v = nv * f32(1u << s.th);
        }
        var t = 0u;
        if (LAYER_ONLY) {
            t = sample_layer(s, u, v, k);
        } else {
        // One level (two when *_MIPMAP_LINEAR blends): without mipmap words that is level 0 with the setup as it is, as before.
        var base = s;
        var p = Pick(0u, 0.0, 0u);
        if (HAS_MIP && s.mip != 0u) {
            p = mip_pick(s, q);
            if (p.linear != 0u) {
                base.flags = base.flags | F_BILINEAR;
            } else {
                base.flags = base.flags & ~F_BILINEAR;
            }
        }
        let levels = select(1u, 2u, p.frac > 0.0);
        let fp = max(max(abs(tex_dx.x), abs(tex_dx.y)), max(abs(tex_dy.x), abs(tex_dy.y)));
        let taps = select(1u, 4u, MIN_FILTER && min_ok && levels == 1u && fp > 1.0);
        var acc = vec3<f32>(0.0);
        for (var j = 0u; j < levels * taps; j = j + 1u) {
            let i = j / taps;
            let n = p.level + i;
            var l = base;
            var lu = u;
            var lv = v;
            if (n != 0u) {
                l = level_setup(base, n);
                if (has(s, F_FST)) {
                    lu = u / f32(1u << n);
                    lv = v / f32(1u << n);
                } else {
                    lu = nu * f32(1u << l.tw);
                    lv = nv * f32(1u << l.th);
                }
            }
            if (taps > 1u) {  // MIN_FILTER: four reads over the footprint
                let o = tex_dx * select(-0.25, 0.25, (j & 1u) != 0u) + tex_dy * select(-0.25, 0.25, (j & 2u) != 0u);
                lu = lu + o.x;
                lv = lv + o.y;
            }
            var c = 0u;
            if (big_piece) {  // (see big_piece; before 21/12 sample ran first too and its reads were thrown away)
                c = sample_layer(l, lu, lv, k);
            } else {
                c = sample(l, lu, lv, k);
            }
            if (taps > 1u) {
                acc = acc + unpack4(c).xyz;
                if (j == 0u) {
                    t = c;
                }
                if (j + 1u == taps) {
                    let m = vec3<u32>(clamp(acc / f32(taps) + vec3<f32>(0.5), vec3<f32>(0.0), vec3<f32>(255.0)));
                    t = m.x | (m.y << 8u) | (m.z << 16u) | (t & 0xFF000000u);
                }
            } else if (i == 0u) {
                t = c;
            } else {
                t = blend_levels(t, c, p.frac);
            }
        }
        }
        let tr = i32(t & 0xFFu);
        let tg = i32((t >> 8u) & 0xFFu);
        let tb = i32((t >> 16u) & 0xFFu);
        let ta = i32(t >> 24u);
        let tcc = has(s, F_TCC);
        if (OVER != 0u) {
            let tfx = mode(s, 20u, 2u);
            if (tfx == 1u) {
                over = tap_over;
            } else {
                let full = (((vec3<i32>(tr, tg, tb) + tap_over) * vec3<i32>(r, g, b)) >> vec3<u32>(7u)) + vec3<i32>(select(0, a, tfx >= 2u));
                let shown = min((((vec3<i32>(tr, tg, tb)) * vec3<i32>(r, g, b)) >> vec3<u32>(7u)) + vec3<i32>(select(0, a, tfx >= 2u)), vec3<i32>(255));
                over = max(full - shown, vec3<i32>(0));
            }
        }
        switch mode(s, 20u, 2u) {
            case 0u {
                r = clamp255((tr * r) >> 7u);
                g = clamp255((tg * g) >> 7u);
                b = clamp255((tb * b) >> 7u);
                if (tcc) {
                    a = clamp255((ta * a) >> 7u);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                b = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = clamp255(ta + a);
                }
            }
            default {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    if (has(s, F_FGE)) {
        let f = i32(at.f);
        let fr = i32(s.fogcol & 0xFFu);
        let fg = i32((s.fogcol >> 8u) & 0xFFu);
        let fb = i32((s.fogcol >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8u;
        g = (f * g + (255 - f) * fg) >> 8u;
        b = (f * b + (255 - f) * fb) >> 8u;
        over = (over * f) >> vec3<u32>(8u);
    }

    var write_fb = true;
    var write_z = !has(s, F_ZMSK);
    var write_alpha = true;
    if (has(s, F_ATE)) {
        let av = u32(a);
        var ok = false;
        switch mode(s, 0u, 3u) {
            case 0u {
                ok = false;
            }
            case 1u {
                ok = true;
            }
            case 2u {
                ok = av < s.aref;
            }
            case 3u {
                ok = av <= s.aref;
            }
            case 4u {
                ok = av == s.aref;
            }
            case 5u {
                ok = av >= s.aref;
            }
            case 6u {
                ok = av > s.aref;
            }
            default {
                ok = av != s.aref;
            }
        }
        if (!ok) {
            switch mode(s, 4u, 2u) {
                case 0u {
                    return;
                }
                case 1u {
                    write_z = false;
                }
                case 2u {
                    write_fb = false;
                }
                default {
                    write_z = false;
                    write_alpha = false;
                }
            }
        }
    }

    if (SOFT_EDGE_Z > 0u && write_z && has(s, F_ATE) && has(s, F_ABE) && a < i32(SOFT_EDGE_Z) && s.aref <= 0x10u &&
        (mode(s, 0u, 3u) == 6u || mode(s, 0u, 3u) == 7u) && mode(s, 12u, 2u) == 0u && mode(s, 14u, 2u) == 1u && mode(s, 16u, 2u) == 0u &&
        mode(s, 18u, 2u) == 1u) {
        write_z = false;
    }

    if (ADD_ONLY) {
        if (write_fb) {
            var cc = i32(s.fix);
            if (mode(s, 16u, 2u) == 0u) {
                cc = a;
            }
            add_sum = add_sum + ((vec3<i32>(r, g, b) * cc) >> vec3<u32>(select(7u, 8u, half_strength)));
            if (OVER != 0u) {
                add_over = add_over + ((over * cc) >> vec3<u32>(select(7u, 8u, half_strength)));
            }
        }
        return;
    }

    if (write_fb) {
        if (!half_strength) {
            half_under = 0u;
        }
        let colclamp = has(s, F_COLCLAMP);
        if (has(s, F_ABE) && (!has(s, F_PABE) || (a & 0x80) != 0)) {
            if (!have_dst) {
                if (EARLY_READS) {
                    dst = frame_value(s, fl, fb_word);
                } else {
                    dst = read_frame(s, fl, k);
                }
            }
            if (half_strength) {
                if (half_under == 0u) {
                    half_under = dst | 0x80000000u;
                } else {
                    dst = (dst & 0xFF000000u) | half_lines;
                }
            }
            let cd = vec3<i32>(i32(dst & 0xFFu), i32((dst >> 8u) & 0xFFu), i32((dst >> 16u) & 0xFFu));
            let cs = vec3<i32>(r, g, b);
            let ad = i32(dst >> 24u);
            let ba = mode(s, 12u, 2u);
            let bb = mode(s, 14u, 2u);
            let bc = mode(s, 16u, 2u);
            let bd = mode(s, 18u, 2u);
            var cc = i32(s.fix);
            if (bc == 0u) {
                cc = a;
            } else if (bc == 1u) {
                cc = ad;
            }
            var av = vec3<i32>(0);
            var bv = vec3<i32>(0);
            var dv = vec3<i32>(0);
            if (ba == 0u) {
                av = cs;
            } else if (ba == 1u) {
                av = cd;
            }
            if (bb == 0u) {
                bv = cs;
            } else if (bb == 1u) {
                bv = cd;
            }
            if (bd == 0u) {
                dv = cs;
            } else if (bd == 1u) {
                dv = cd;
            }
            var o = (((av - bv) * cc) >> vec3<u32>(7u)) + dv;
            if (OVER != 0u) {
                var under = vec3<i32>(0);
                if (ba == 1u || bb == 1u || bd == 1u) {
                    under = over_open(atomicLoad(&vram[fl.word * SCALE * SCALE + k + OVER]));
                }
                let oa = select(select(vec3<i32>(0), under, ba == 1u), over, ba == 0u);
                let ob = select(select(vec3<i32>(0), under, bb == 1u), over, bb == 0u);
                let od = select(select(vec3<i32>(0), under, bd == 1u), over, bd == 0u);
                over = max((((av + oa - bv - ob) * cc) >> vec3<u32>(7u)) + dv + od - clamp(o, vec3<i32>(0), vec3<i32>(255)), vec3<i32>(0));
                if (half_strength) {
                    over = (over + under) >> vec3<u32>(1u);
                }
                if (!colclamp) {
                    over = vec3<i32>(0);
                }
            }
            if (colclamp) {
                o = clamp(o, vec3<i32>(0), vec3<i32>(255));
            } else {
                o = o & vec3<i32>(0xFF);
            }
            if (half_strength) {
                half_lines = u32(o.x) | (u32(o.y) << 8u) | (u32(o.z) << 16u);
                o = (o + vec3<i32>(i32(half_under & 0xFFu), i32((half_under >> 8u) & 0xFFu), i32((half_under >> 16u) & 0xFFu)) + vec3<i32>(1)) >> vec3<u32>(1u);
            }
            r = o.x;
            g = o.y;
            b = o.z;
        } else if (!colclamp) {
            r = r & 0xFF;
            g = g & 0xFF;
            b = b & 0xFF;
            over = vec3<i32>(0);
        }
        var out_a = u32(a & 0xFF);
        if (has(s, F_FBA)) {
            out_a = out_a | 0x80u;
        }
        var mask = s.fbmsk;
        if (!write_alpha) {
            mask = mask | 0xFF000000u;
        }
        if (OVER != 0u && (mask & 0xFFFFFFu) == 0u) {
            over_store(fl.word * SCALE * SCALE + k, select(over_pack(over), 0u, s.fpsm == PSMCT16 || s.fpsm == PSMCT16S));
        }
        if (EARLY_READS && fb_read) {
            write_frame_word(s, fl, k, u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (out_a << 24u), mask, fb_word);
        } else {
            write_frame(s, fl, k, u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (out_a << 24u), mask);
        }
    }
    if (write_z && zte) {
        if (EARLY_READS && z_read && zl.mask != 0xFFFFFFFFu && !(write_fb && zl.word == fl.word)) {
            store_diff(zl, k, (z_word >> zl.shift) & zl.mask, z);
        } else {
            store(zl, k, z);
        }
    }
}

const PRIM_WORDS: u32 = 28u;
const SETUP_WORDS: u32 = 40u;
const MIP_WORDS: u32 = 8u;

// uni(v): v, a value that is the same in every invocation of the workgroup (the tile's list and the shapes in it), said to the shader
// compiler. Without it the AMD compiler kept every shape's words and set-up in each pixel's own registers: on the AMD chip inside a Ryzen
// at 2x a battle drew 15% faster with it (22/12). gpu.cpp writes subgroupBroadcastFirst in here when the device has subgroup operations
// (with_subgroups); without them the value is given back as it is. The same value either way: the pictures do not change.
fn uni(v: u32) -> u32 {
    return v;  // (uni)
}

fn fat(i: u32) -> f32 {
    return bitcast<f32>(data[i]);
}

fn vertex_attr(p: u32, n: u32) -> vec4<f32> {
    let c = data[p + 12u + n];
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

fn vertex_tex(p: u32, n: u32) -> vec4<f32> {
    return vec4<f32>(fat(p + 15u + n * 3u), fat(p + 16u + n * 3u), fat(p + 17u + n * 3u), f32((data[p + 11u] >> (n * 8u)) & 0xFFu));
}

fn z_at(p: u32, d: f32) -> u32 {
    let z0 = data[p + 24u];
    let step = floor(d);
    if (step >= 0.0) {
        return z0 + u32(min(step, f32(0xFFFFFFFFu - z0)));
    }
    return z0 - u32(min(-step, f32(z0)));
}

// How wide and how high one pixel of the console is in a shape of the wide screen's HUD (kFine, gs.cpp wide_hud): squeezed to 3/4 across (5/6 with kTen), a page's to 21/26 (kPage; 35/39), and with kLow to 21/26 down; a piece of a
// picture cut in strips (kOpen): as its own strip was
fn fine_pixel(marks: u32, size: vec2<f32>, texels: vec2<f32>) -> vec2<f32> {
    if ((marks & 0x1000u) != 0u) {
        return size / max(texels, vec2<f32>(0.01));
    }
    let ten = (marks & 0x4000u) != 0u;
    let less = select(21.0 / 26.0, 35.0 / 39.0, ten);
    return vec2<f32>(select(select(0.75, 5.0 / 6.0, ten), less, (marks & 0x8000u) != 0u), select(1.0, less, (marks & 0x2000u) != 0u));
}

// The texels the console reads of an upright rectangle drawn as triangles (one's corners, in texels and in pixels), at its pixels' corners: from the first corner's, which may lie in the
// middle of a texel, to one less than the last one's; from the other end where the texture runs backwards. One more, the neighbour on the sheet, showed as a thin line at the right
// (Final Fantasy X's list of items in 16:10, 27/12). Along the level edge and the upright one, whichever it follows. First texel (xy), last one (zw)
fn piece_texels(e0: vec2<f32>, e1: vec2<f32>, e2: vec2<f32>, p0: vec2<f32>, p1: vec2<f32>, p2: vec2<f32>) -> vec4<f32> {
    let ea = select(select(e0 - e2, e2 - e1, p1.y == p2.y), e1 - e0, p0.y == p1.y) * sign(select(select(p0.x - p2.x, p2.x - p1.x, p1.y == p2.y), p1.x - p0.x, p0.y == p1.y));
    let eb = select(select(e0 - e2, e2 - e1, p1.x == p2.x), e1 - e0, p0.x == p1.x) * sign(select(select(p0.y - p2.y, p2.y - p1.y, p1.x == p2.x), p1.y - p0.y, p0.x == p1.x));
    let back = select(vec2<f32>(0.0), vec2<f32>(1.0), ea + eb < vec2<f32>(0.0));
    return vec4<f32>(floor(min(e0, min(e1, e2)) + back + 0.07), floor(max(e0, max(e1, e2)) + back - 0.93));
}

fn edge_in(w: f32, inclusive: u32) -> bool {
    return w > 0.0 || (w == 0.0 && inclusive != 0u);
}

fn shade_at(p: u32, s: Setup, x: i32, y: i32, k: u32, px: f32, py: f32) {
    rt_copy = false;
    min_ok = false;
    // (every shape writes these before it reads them, under the flags reset here: set at the start, nothing of them is carried from one
    // shape to the next, which the shader compiler cannot see by itself; it kept them in registers through the whole loop)
    photo_lo = vec2<f32>(0.0);
    photo_hi = vec2<f32>(0.0);
    contour_lo = vec2<i32>(-1000000);
    contour_hi = vec2<i32>(1000000);
    cell_lo = vec2<f32>(0.0);
    cell_hi = vec2<f32>(0.0);
    tex_dx = vec2<f32>(0.0);
    tex_dy = vec2<f32>(0.0);
    // word 1: the kind of shape in the low byte, bit 8 when the texture is an upscaled picture the GS drew (gpu.cpp, kUpscaledSource)
    var kind = data[p + 1u] & 0xFFu;
    // (V_TRI, V_LINE: the kinds the batch cannot have folded into the sprite's, so that the switch below keeps only the others' code;
    // a kind the batch has is left as it is)
    if (!V_TRI && !V_LINE) {
        kind = 1u;
    } else if (!V_SPRITE && !V_LINE) {
        kind = 0u;
    } else if (!V_LINE) {
        kind = min(kind, 1u);
    } else if (!V_TRI) {
        kind = max(kind, 1u);
    }
    upscaled_source = V_UPSCALED && !LAYER_ONLY && (data[p + 1u] & 0x100u) != 0u;
    var at: Attr;
    sharp_sprite = false;
    fine_shape = false;
    contour_point = false;
    big_piece = false;
    photo = false;
    cell = false;
    cell_deep = false;
    cell_edges = 0u;
    switch kind {
        case 0u {
            if (!V_TRI) {  // (never: raster_variant saw no triangle in the batch)
                return;
            }
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let x2 = fat(p + 8u);
            let y2 = fat(p + 9u);
            let inv = fat(p + 10u);
            // The HUD and the menus of the wide screen (kFine, gs.cpp wide_hud) are squeezed, so their corners lie between the console's pixels: they
            // cover the samples whose middle lies in them. By the console's pixels they lost up to one at the left and read the next picture of the
            // sheet at the right (Final Fantasy X's HP without the first stroke of its H, 27/12).
            let fine = V_TRI_2D && !LAYER_ONLY && (data[p + 1u] & 0x800u) != 0u;
            let mx = select(px, px + 0.5 / f32(SCALE), fine);
            let my = select(py, py + 0.5 / f32(SCALE), fine);
            let s0 = cross2(x1 - mx, y2 - my, x2 - mx, y1 - my) * inv;
            let s1 = cross2(x2 - mx, y0 - my, x0 - mx, y2 - my) * inv;
            let c2 = cross2(x0 - mx, y1 - my, x1 - mx, y0 - my) * inv;
            let inclusive = data[p + 27u];
            // An edge that is exactly horizontal or vertical decides coverage at the console pixel's centre, as a sprite does
            // below: 2D pieces laid side by side for the console's grid (Digital Devil Saga's solar-noise dial is two
            // rectangles, x 27-56.5 and 57-86.5) leave a gap narrower than a pixel that covers no console pixel centre but
            // does cover the finer samples of a scaled picture (a seam). Slanted edges keep the finer samples.
            let cx = select(f32(x), mx, fine);
            let cy = select(f32(y), my, fine);
            // Only for half of an upright rectangle (one horizontal and one vertical edge) at one depth, i.e. a 2D piece: its
            // other half shares the slanted edge and tests it the same way. A triangle with a single straight edge next to other
            // triangles' slanted edges would decide that line differently from its neighbours (specks along the dial's inner
            // fan, drawn untextured), and small 3D triangles often have straight edges by chance on the 1/16-pixel grid (specks
            // in hair). So: textured, one depth, one horizontal and one vertical edge.
            let flat = y0 == y1 || y1 == y2 || y2 == y0;
            let upright = x0 == x1 || x1 == x2 || x2 == x0;
            let level = fat(p + 25u) == 0.0 && fat(p + 26u) == 0.0;
            let rect = LAYER_ONLY || ((SCALE > 1u || fine) && flat && upright && level && has(s, F_TME));
            let a0 = rect && (x1 == x2 || y1 == y2);
            let a1 = rect && (x2 == x0 || y2 == y0);
            let a2 = rect && (x0 == x1 || y0 == y1);
            let ce0 = cross2(x1 - cx, y2 - cy, x2 - cx, y1 - cy) * inv;
            let ce1 = cross2(x2 - cx, y0 - cy, x0 - cx, y2 - cy) * inv;
            let ce2 = cross2(x0 - cx, y1 - cy, x1 - cx, y0 - cy) * inv;
            // Such a half covers a sample only when the console pixel's centre lies in the whole rectangle, i.e. the triangle's
            // bounding box (left and top inclusive, as the edge rule): the half's own two straight edges are only two of the
            // rectangle's four. Tested on those two alone, the half below a diagonal took the samples next to its far corner whose
            // pixel centre is in the rectangle to its left or above, while that rectangle took them too (its pixel), and the
            // samples there that neither half wanted stayed empty: every shared edge of a mesh of 2D pieces drew a line, bright
            // where an added glow was drawn twice (Medal of Honor: Vanguard's muzzle flash at 4x, public #114).
            let rx0 = min(x0, min(x1, x2));
            let rx1 = max(x0, max(x1, x2));
            let ry0 = min(y0, min(y1, y2));
            let ry1 = max(y0, max(y1, y2));
            if (!LAYER_ONLY && rect && (cx < rx0 || cx >= rx1 || cy < ry0 || cy >= ry1)) {   // (a layer: raster has tested its box)
                return;
            }
            // Inside the rectangle the diagonal decides at the sample (the two halves meet there at the finer resolution); a sample
            // outside the rectangle (past its right or bottom edge, in a pixel whose centre is inside) belongs to the half that holds
            // the pixel's centre, as on the console, and takes its colour, texture coordinates and depth from that centre, not from
            // beyond the shape. Both halves see the same rectangle, so each such sample is taken by exactly one of them; a sliver
            // whose straight edge passes a pixel centre does not spread into the rows beyond it (lines along the rain ripples).
            let inside = mx >= rx0 && mx < rx1 && my >= ry0 && my < ry1;
            let at_s = !rect || inside;
            // A cell of a sheet (cell_clamp: fog, clouds, skies made of quads that each show one cell of a texture) is covered as on
            // the console, at the console pixel's centre: its quads meet along slanted edges that leave hairline gaps and overlaps
            // between them, too thin for any console pixel centre but not for the finer samples (a grid of lines through the fog).
            // Its colour and texture are still read at each sample, kept inside the cell.
            // (blended shapes only: fog, clouds and skies are drawn over what is behind them; the solid walls and rocks of the world
            // also come in 16-texel cells, and on them the console-centre rule left their outlines blocky and their seams dotted)
            // (cell_cond is cell_clamp's condition below; with it and !rect, cell_box tells whether this is a cell and sets the cell's
            // state, which cell_clamp would set again the same way. Without CELL_COVER the coverage does not use it, so it runs after the
            // coverage test, for the samples the triangle covers, and once: before 21/12 every sample of the box ran it, and twice.)
            let cell_cond = V_CELL && !LAYER_ONLY && CELL_CLAMP && SCALE > 1u && has(s, F_TME) && has(s, F_ABE) && !upscaled_source && !mip_levels(s) &&
                            mode(s, 24u, 2u) != 0u && mode(s, 24u, 2u) != 3u && mode(s, 26u, 2u) != 0u && mode(s, 26u, 2u) != 3u;
            let cell_try = cell_cond && !rect;
            var cellq = false;
            if (CELL_COVER && cell_try) {
                cellq = cell_box(s, vertex_tex(p, 0u), vertex_tex(p, 1u), vertex_tex(p, 2u));
            }
            // (only the edges along the cell's border: the diagonal between a quad's two halves is shared by them alone and stays fine)
            let in0 = a0 || edge_in(select(select(ce0, s0, at_s), ce0, cellq && CELL_COVER && (cell_edges & 1u) != 0u), inclusive & 1u);
            let in1 = a1 || edge_in(select(select(ce1, s1, at_s), ce1, cellq && CELL_COVER && (cell_edges & 2u) != 0u), inclusive & 2u);
            let in2 = a2 || edge_in(select(select(ce2, c2, at_s), ce2, cellq && CELL_COVER && (cell_edges & 4u) != 0u), inclusive & 4u);
            if (!in0 || !in1 || !in2) {
                return;
            }
            if (!CELL_COVER && cell_try) {
                cellq = cell_box(s, vertex_tex(p, 0u), vertex_tex(p, 1u), vertex_tex(p, 2u));
            }
            // (a cell's sample taken by the console-centre rule from beyond the cell's border is shaded at the pixel's centre when
            // that lies in the triangle, as for the rectangles above: its colour and alpha are not run on past the quad's corner)
            let past_border = cellq && CELL_COVER && (!edge_in(s0, inclusive & 1u) || !edge_in(s1, inclusive & 2u) || !edge_in(c2, inclusive & 4u));
            let centre_in = edge_in(ce0, inclusive & 1u) && edge_in(ce1, inclusive & 2u) && edge_in(ce2, inclusive & 4u);
            let extended = !at_s || (past_border && centre_in);
            var qx = select(px, cx, extended);
            var qy = select(py, cy, extended);
            // The finer samples of the last native pixel row and column lie past its corner (x + 1/SCALE ...), where a 2D piece's
            // texture coordinates run on beyond the texels the console reads: the neighbour on the texture sheet (another letter,
            // another icon, the sheet's border) shows as a thin line along the piece's right and bottom edges, filtered or not (lines
            // around text and in menus at 2x and up). As for sprites: the colour, texture coordinates and depth are taken within the
            // native pixels the rectangle covers, so its edges end on its own texels as at native size; inside it nothing changes.
            // Only the last native column and row move (the samples there all take the place of its corner, which the console reads);
            // at 1x `rect` is false. An upscaled picture read back by its own samples (a full-screen effect drawn in strips) is left
            // alone, as for sprites: its samples lie inside the native pixels it covers, and flattening them would make each strip's
            // last column blocky.
            // A 2D piece drawn as two triangles with its texture one to one (Final Fantasy X's PAUSE): drawn along its contours as
            // a sprite is (sample_contour), with each sample read at its own place in the pixel.
            // (a big piece is known as one for the samples past its end too, which are read at their pixel's centre: a texel's middle, where
            // sample_layer gives that texel, as sample did)
            if (LAYER_ONLY) {
                big_piece = true;
            } else if (fine) {
                if (rect && has(s, F_FST)) {   // (as below, with the console's pixel as wide as the squeeze left it)
                    let e0 = vertex_tex(p, 0u).xy / 16.0;
                    let e1 = vertex_tex(p, 1u).xy / 16.0;
                    let e2 = vertex_tex(p, 2u).xy / 16.0;
                    let lo = min(e0, min(e1, e2));
                    let hi = max(e0, max(e1, e2));
                    let size = vec2<f32>(rx1 - rx0, ry1 - ry0);
                    let whole = fine_pixel(data[p + 1u], size, hi - lo);
                    qx = mx - 0.5 * whole.x;
                    qy = my - 0.5 * whole.y;
                    let hd = V_DEC && s.dec != 0xFFFFFFFFu && ((s.dec >> 28u) & 7u) > 0u;
                    let open = (data[p + 1u] & 0x1000u) != 0u;
                    if (hd && !open && !upscaled_source && !mip_levels(s)) {
                        let texels = piece_texels(e0, e1, e2, vec2<f32>(x0, y0), vec2<f32>(x1, y1), vec2<f32>(x2, y2));
                        piece_cell(texels.xy, texels.zw + vec2<f32>(1.0));
                    } else if (hd || upscaled_source || mip_levels(s)) {
                    } else if (SHARP != 0u && CONTOUR_2D && (has(s, F_BILINEAR) || paletted_psm(s.tpsm)) && all(abs((hi - lo) * whole - size) <= size * 0.02 + 0.07)) {
                        sharp_sprite = true;
                        fine_shape = true;
                        contour_point = !has(s, F_BILINEAR);
                        if (!open) {
                            let texels = piece_texels(e0, e1, e2, vec2<f32>(x0, y0), vec2<f32>(x1, y1), vec2<f32>(x2, y2));
                            contour_lo = vec2<i32>(texels.xy);
                            contour_hi = vec2<i32>(texels.zw);
                        }
                    } else if (has(s, F_BILINEAR) && !open) {
                        qx = clamp(qx, rx0, max(rx0, rx1 - whole.x));
                        qy = clamp(qy, ry0, max(ry0, ry1 - whole.y));
                    }
                }
            } else if (V_TRI_2D && rect && SHARP != 0u && CONTOUR_2D && has(s, F_FST) && !upscaled_source && !mip_levels(s) &&
                (has(s, F_BILINEAR) || paletted_psm(s.tpsm)) && !(s.dec != 0xFFFFFFFFu && ((s.dec >> 28u) & 7u) > 0u)) {
                let e0 = vertex_tex(p, 0u).xy / 16.0;
                let e1 = vertex_tex(p, 1u).xy / 16.0;
                let e2 = vertex_tex(p, 2u).xy / 16.0;
                let o = e0 - vec2<f32>(x0, y0);
                let d1 = abs(e1 - vec2<f32>(x1, y1) - o);
                let d2 = abs(e2 - vec2<f32>(x2, y2) - o);
                let one_to_one = max(max(d1.x, d1.y), max(d2.x, d2.y)) <= 0.07;   // (a sixteenth of a pixel is right, see layer_half in gpu.cpp)
                big_piece = LAYER_2D && one_to_one &&
                    max(max(abs(e1.x - e0.x), abs(e2.x - e0.x)), max(abs(e1.y - e0.y), abs(e2.y - e0.y))) >= 128.0;  // (see big_piece)
                if (one_to_one && !big_piece && at_s) {
                    sharp_sprite = true;
                    contour_point = !has(s, F_BILINEAR);
                    contour_lo = vec2<i32>(floor(min(e0, min(e1, e2))));
                    contour_hi = vec2<i32>(ceil(max(e0, max(e1, e2)))) - vec2<i32>(1);
                    let centre = 0.5 / f32(SCALE) - 0.5;
                    qx = px + centre;
                    qy = py + centre;
                }
            }
            if (rect && EDGE_CLAMP && !upscaled_source && !fine) {
                let ax = ceil(rx0);
                let ay = ceil(ry0);
                qx = clamp(qx, ax, max(ax, ceil(rx1) - 1.0));
                qy = clamp(qy, ay, max(ay, ceil(ry1) - 1.0));
            }
            let w0 = cross2(x1 - qx, y2 - qy, x2 - qx, y1 - qy) * inv;
            let w1 = cross2(x2 - qx, y0 - qy, x0 - qx, y2 - qy) * inv;
            let w2 = 1.0 - w0 - w1;
            // Colour and fog as the first vertex's value plus weighted differences, like the depth: a value that is the same
            // at all vertices (flat shading) comes out exactly instead of a hair below, which truncation would turn into one
            // less (raster.cpp, lerp3).
            let c0 = vertex_attr(p, 0u);
            if (LAYER_ONLY) {   // (one colour, one fog, one depth: what the sums below give for them, exactly)
                let uv = weighted4(vertex_tex(p, 0u), vertex_tex(p, 1u), vertex_tex(p, 2u), w0, w1, w2);
                at = Attr(c0.x, c0.y, c0.z, c0.w, uv.x, uv.y, 1.0, f32(data[p + 11u] & 0xFFu), data[p + 24u]);
                break;
            }
            let c = bary4(c0, vertex_attr(p, 1u), vertex_attr(p, 2u), w1, w2);
            let t0 = vertex_tex(p, 0u);
            let t1 = vertex_tex(p, 1u);
            let t2 = vertex_tex(p, 2u);
            var t = weighted4(t0, t1, t2, w0, w1, w2);
            t.w = bary1(t0.w, t1.w, t2.w, w1, w2);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, z_at(p, sum2(fat(p + 25u), fat(p + 26u), w1, w2)));
            if (V_TEX && MIN_FILTER && !LAYER_ONLY && SCALE > 1u && has(s, F_TME) && has(s, F_BILINEAR) && !has(s, F_FST) && !rect && !cellq && !big_piece &&
                !sharp_sprite && !upscaled_source && !mip_levels(s)) {
                let dw0 = vec2<f32>(y1 - y2, x2 - x1) * inv;
                let dw1 = vec2<f32>(y2 - y0, x0 - x2) * inv;
                let dw2 = -dw0 - dw1;
                let dsx = t0.xyz * dw0.x + t1.xyz * dw1.x + t2.xyz * dw2.x;
                let dsy = t0.xyz * dw0.y + t1.xyz * dw1.y + t2.xyz * dw2.y;
                var qq = t.z;
                if (qq == 0.0) {
                    qq = 1.0;
                }
                let size = vec2<f32>(f32(1u << s.tw), f32(1u << s.th)) / (qq * qq * f32(SCALE));
                tex_dx = (dsx.xy * qq - t.xy * dsx.z) * size;
                tex_dy = (dsy.xy * qq - t.xy * dsy.z) * size;
                min_ok = true;
            }
            // A quad cut from a sheet of cells and drawn as two triangles (Final Fantasy X's fog, clouds and skies: 64x64-texel cells
            // of one texture with CLAMP, the next cell's picture right beside it). At native size every pixel centre lies inside the
            // quad, so its reads stay in the cell; upscaled, the samples near an edge read the texels just across it (the interpolated
            // u a hair under the cell's first texel, or a bilinear read half a texel over), and the sky showed a grid of lines.
            // When all three corners sit on whole texels of a 16-texel grid, the reads are kept inside that cell (cell_clamp).
            if (cell_cond && !cell_try) {  // (cell_try: cell_box has run with these corners already)
                cell_clamp(s, t0, t1, t2);
            }
        }
        case 1u {
            if (!V_SPRITE) {
                return;
            }
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let dx = fat(p + 6u);
            let dy = fat(p + 7u);
            let a = vertex_tex(p, 0u);
            let b = vertex_tex(p, 1u);
            var du = b.x - a.x;
            var dv = b.y - a.y;
            if (has(s, F_FST)) {
                du = du / 16.0;
                dv = dv / 16.0;
            } else {
                var q = b.z;
                if (q == 0.0) {
                    q = 1.0;
                }
                du = du / q * f32(1u << s.tw);
                dv = dv / q * f32(1u << s.th);
            }
            // (squeezed for the wide screen: see the triangles above)
            let fine = (data[p + 1u] & 0x800u) != 0u;
            let open = fine && (data[p + 1u] & 0x1000u) != 0u;
            var whole = vec2<f32>(1.0);
            if (fine) {
                whole = fine_pixel(data[p + 1u], abs(vec2<f32>(dx, dy)), abs(vec2<f32>(du, dv)));
            }
            // one texel to one pixel at the PS2's resolution (within 2 %): 2D art drawn at its own size
            sharp_sprite = V_SPRITE_TEX && SHARP != 0u && (SCALE > 1u || fine) && abs(abs(du) * whole.x - abs(dx)) <= abs(dx) * 0.02 && abs(abs(dv) * whole.y - abs(dy)) <= abs(dy) * 0.02;
            fine_shape = fine;
            contour_lo = vec2<i32>(-1000000);
            contour_hi = vec2<i32>(1000000);
            if (sharp_sprite && has(s, F_FST) && !open) {  // (a piece cut from a sheet of letters or icons: its neighbours stay out of the curve)
                contour_lo = vec2<i32>(floor(min(a.xy, b.xy) / 16.0));
                contour_hi = vec2<i32>(ceil(max(a.xy, b.xy) / 16.0)) - vec2<i32>(1);
                if (fine) {   // (the texels the console reads: see the triangles)
                    let back = select(vec2<f32>(0.0), vec2<f32>(1.0), vec2<f32>(du * dx, dv * dy) < vec2<f32>(0.0));
                    contour_lo = vec2<i32>(floor(min(a.xy, b.xy) / 16.0 + back + 0.07));
                    contour_hi = vec2<i32>(floor(max(a.xy, b.xy) / 16.0 + back - 0.93));
                }
            }
            // The GS samples a pixel at its top left corner, and 2D art is laid out for that: a sprite from x.5 with texels from u.5
            // puts every pixel on a texel centre. Upscaled, the samples x, x + 1/SCALE ... spread from that corner
            // across the pixel, so half of them fell between two texels and blended them: text was soft and half a pixel off. Each
            // sample stands for its own place in the pixel instead (its centre, less the half pixel the corner is from the middle).
            let centre = select(0.0, 0.5 / f32(SCALE) - 0.5, SCALE > 1u);
            var ux = px + centre;
            var uy = py + centre;
            if (fine) {
                ux = px + 0.5 / f32(SCALE) - 0.5 * whole.x;
                uy = py + 0.5 / f32(SCALE) - 0.5 * whole.y;
            }
            let is_hd_override = V_DEC && s.dec != 0xFFFFFFFFu && ((s.dec >> 28u) & 7u) > 0u;
            if (is_hd_override && fine && !open && has(s, F_FST) && !upscaled_source && !mip_levels(s)) {   // (a piece of a sheet in HD: see the triangles)
                let back = select(vec2<f32>(0.0), vec2<f32>(1.0), vec2<f32>(du * dx, dv * dy) < vec2<f32>(0.0));
                piece_cell(floor(min(a.xy, b.xy) / 16.0 + back + 0.07), floor(max(a.xy, b.xy) / 16.0 + back - 0.93) + vec2<f32>(1.0));
            }
            let direct = s.tpsm == 0x00u || s.tpsm == 0x01u || s.tpsm == 0x02u || s.tpsm == 0x0Au || s.tpsm >= 0x30u;
            // (a bilinear read of an upscaled picture is exact one to one by itself: snapped, all its samples would read the same spot)
            var point = has(s, F_TME) && !is_hd_override && (!has(s, F_BILINEAR) || (direct && !upscaled_source)) && !mip_levels(s);
            let near_x = abs(abs(du) - abs(dx)) <= abs(dx) * 0.05;
            let near_y = abs(abs(dv) - abs(dy)) <= abs(dy) * 0.05;
            let exact = abs(du) >= abs(dx) * 0.999 && abs(dv) >= abs(dy) * 0.999;
            rt_copy = V_SPRITE_TEX && SCALE > 1u && has(s, F_TME) && direct && s.dec == 0xFFFFFFFFu && near_x && near_y && !exact;
            let paletted = s.tpsm == 0x13u || s.tpsm == 0x14u || s.tpsm == 0x1Bu || s.tpsm == 0x24u || s.tpsm == 0x2Cu;
            // (not a picture the GS drew itself, kRenderedSource in gpu.cpp: Final Fantasy X's underwater wave pass copies the frame
            // with such a sprite, and smoothed between whole texels the copy came out pixelated)
            let rendered_source = (data[p + 1u] & 0x200u) != 0u;
            photo = V_SPRITE_TEX && PHOTO_SMOOTH && SCALE > 1u && has(s, F_TME) && has(s, F_FST) && !paletted && !upscaled_source && !rendered_source && !is_hd_override && !mip_levels(s) &&
                    abs(dx) >= 256.0 && abs(dy) >= 8.0 && near_x && near_y;
            if (sharp_sprite && CONTOUR_2D && paletted && !has(s, F_BILINEAR) && !is_hd_override && !mip_levels(s) && !upscaled_source) {
                point = false;
                contour_point = true;
            }
            if (photo) {
                point = false;
                rt_copy = false;
                sharp_sprite = false;
                photo_lo = vec2<f32>(min(a.x, b.x), min(a.y, b.y)) / 16.0;
                photo_hi = vec2<f32>(max(a.x, b.x), max(a.y, b.y)) / 16.0;
            }
            if (point && !fine && abs(du) >= abs(dx) * 0.999) {
                ux = f32(x);
            }
            if (point && !fine && abs(dv) >= abs(dy) * 0.999) {
                uy = f32(y);
            }
            let cx = select(f32(x), px + 0.5 / f32(SCALE), fine);
            let cy = select(f32(y), py + 0.5 / f32(SCALE), fine);
            if ((SCALE > 1u || fine) && (cx < min(x0, x0 + dx) || cx >= max(x0, x0 + dx) || cy < min(y0, y0 + dy) || cy >= max(y0, y0 + dy))) {
                return;
            }
            // Upscaled, the extra samples of the last native pixel row and column sit past it (x + 1/3, x + 2/3 ...), so a bilinear
            // sprite reads up to most of a texel beyond the ones it covers at native size: the neighbour in the texture shows as a
            // line along that edge (button icons cut from a sheet get a dark line under them). Keep the sample within the native
            // pixels the sprite covers: inside it still blends smoothly, at its edges it ends on its own texels as at native size.
            // (An upscaled picture read by its own samples needs no such clamp: they lie inside the native pixels the sprite covers.)
            if (fine) {
                if (!upscaled_source && !is_hd_override && !open && has(s, F_BILINEAR) && !(sharp_sprite && CONTOUR_2D)) {
                    ux = clamp(ux, min(x0, x0 + dx), max(min(x0, x0 + dx), max(x0, x0 + dx) - whole.x));
                    uy = clamp(uy, min(y0, y0 + dy), max(min(y0, y0 + dy), max(y0, y0 + dy) - whole.y));
                }
            } else if (SCALE > 1u && !upscaled_source) {
                let ax = ceil(min(x0, x0 + dx));
                let ay = ceil(min(y0, y0 + dy));
                ux = clamp(ux, ax, max(ax, ceil(max(x0, x0 + dx)) - 1.0));
                uy = clamp(uy, ay, max(ay, ceil(max(y0, y0 + dy)) - 1.0));
            }
            var tx = 0.0;
            var ty = 0.0;
            if (dx != 0.0) {
                tx = (ux - x0) / dx;
            }
            if (dy != 0.0) {
                ty = (uy - y0) / dy;
            }
            let c = vertex_attr(p, 1u);
            at = Attr(c.x, c.y, c.z, c.w, lerp1(a.x, b.x, tx), lerp1(a.y, b.y, ty), b.z, b.w, data[p + 24u]);
            // The frame blended with itself moved o pixels (Final Fantasy X under water, kSelfShift in gpu.cpp): upscaled, the copy is
            // moved o samples, not o pixels, so the softening is as small on screen as at the console's size and nothing shows twice.
            // (At native size the read at u = x + o lands o - 1/2 pixels on; here u = px + o / SCALE lands o - 1/2 samples on.)
            if (SCALE > 1u && SELF_SHIFT_FINE && has(s, F_FST) && (data[p + 1u] & 0x400u) != 0u) {
                // The read stays inside the rows and columns the sprite covers: past them lies the memory under the frame, which
                // showed as a coloured line along the bottom of the screen.
                let hi_u = max(x0, x0 + dx) - 1.0 / f32(SCALE);
                let hi_v = max(y0, y0 + dy) - 1.0 / f32(SCALE);
                at.s = min(px + (at.s / 16.0 - ux) / f32(SCALE), hi_u) * 16.0;
                at.t = min(py + (at.t / 16.0 - uy) / f32(SCALE), hi_v) * 16.0;
            }
        }
        case 2u {
            if (!V_LINE) {
                return;
            }
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let steps = i32(data[p + 8u]);
            let count = max(steps, 1);
            if (SCALE > 1u && SMOOTH_LINES) {
                // Upscaled, a line is drawn along its true path at the finer samples, one native pixel thick across its minor axis,
                // instead of as a staircase of whole native pixels with gaps where the steps of two segments meet (Final Fantasy X's
                // minimap: the rings round the arrows and the dotted path looked pixelated). The native pixel round(c) is the square
                // [round(c), round(c) + 1) of samples, so the path runs half a pixel down and right of the vertices, and each sample
                // is taken at its centre. Along the major axis it runs from half a pixel before the first vertex to half a pixel before
                // the last (that pixel is not drawn, as on the console), so the segments of a strip meet without gaps.
                let qx = px + 0.5 / f32(SCALE);
                let qy = py + 0.5 / f32(SCALE);
                let major_x = abs(x1 - x0) >= abs(y1 - y0);
                let m0 = select(y0, x0, major_x) + 0.5;
                let n0 = select(x0, y0, major_x) + 0.5;
                let dm = select(y1 - y0, x1 - x0, major_x);
                let dn = select(x1 - x0, y1 - y0, major_x);
                let qm = select(qy, qx, major_x);
                let qn = select(qx, qy, major_x);
                // distance along the major axis from the first vertex; a line shorter than a pixel still draws its one pixel
                let len = abs(dm);
                var u = qm - m0;
                if (dm < 0.0) {
                    u = -u;
                }
                if (u < -0.5 || u >= max(len, 1.0) - 0.5) {
                    return;
                }
                var t = 0.0;
                if (len > 0.0) {
                    t = clamp(u / len, 0.0, 1.0);
                }
                let off = qn - (n0 + dn * t);
                if (off < -0.5 || off >= 0.5) {
                    return;
                }
                let lc = lerp4(vertex_attr(p, 0u), vertex_attr(p, 1u), t);
                let le0 = vertex_tex(p, 0u);
                let le1 = vertex_tex(p, 1u);
                var ltex = weighted2(le0, le1, t);
                ltex.w = lerp1(le0.w, le1.w, t);
                at = Attr(lc.x, lc.y, lc.z, lc.w, ltex.x, ltex.y, ltex.z, ltex.w, z_at(p, fat(p + 25u) * t));
                plot(s, x, y, k, at);
                return;
            }
            var guess = 0;
            if (abs(x1 - x0) >= abs(y1 - y0)) {
                if (x1 != x0) {
                    guess = i32(round((px - x0) / (x1 - x0) * f32(steps)));
                }
            } else {
                guess = i32(round((py - y0) / (y1 - y0) * f32(steps)));
            }
            var hit = -1;
            for (var k = guess - 1; k <= guess + 1; k = k + 1) {
                if (k < 0 || k >= count || hit >= 0) {
                    continue;
                }
                var t = 0.0;
                if (steps != 0) {
                    t = f32(k) / f32(steps);
                }
                if (i32(round(x0 + (x1 - x0) * t)) == x && i32(round(y0 + (y1 - y0) * t)) == y) {
                    hit = k;
                }
            }
            if (hit < 0) {
                return;
            }
            var t = 0.0;
            if (steps != 0) {
                t = f32(hit) / f32(steps);
            }
            let c0 = vertex_attr(p, 0u);
            let c = lerp4(c0, vertex_attr(p, 1u), t);
            let e0 = vertex_tex(p, 0u);
            let e1 = vertex_tex(p, 1u);
            var tex = weighted2(e0, e1, t);
            tex.w = lerp1(e0.w, e1.w, t);
            at = Attr(c.x, c.y, c.z, c.w, tex.x, tex.y, tex.z, tex.w, z_at(p, fat(p + 25u) * t));
        }
        default {
            if (!V_LINE || x != i32(data[p + 4u]) || y != i32(data[p + 5u])) {
                return;
            }
            let c = vertex_attr(p, 0u);
            let t = vertex_tex(p, 0u);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, data[p + 24u]);
        }
    }
    plot(s, x, y, k, at);
}

@compute @workgroup_size(64)
fn decode(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    let s = load_setup(prm(0u));
    let x = i & ((1u << s.tw) - 1u);
    let y = i >> s.tw;
    decoded[prm(1u) + i] = convert(s, load_at(addr(s.tf, x, y), 0u));
}

@compute @workgroup_size(64)
fn snapshot(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(1u)) {
        return;
    }
    if (prm(4u) != 0u) {   // only the pixels the batch's textures read: prm 4 rectangles of the picture (gpu.cpp small_copies), each with the number of its first pixel
        let table = prm(5u);
        let n = i / (SCALE * SCALE);
        var r = 0u;
        while (r + 1u < prm(4u) && data[table + 8u + r * 3u] <= n) {
            r = r + 1u;
        }
        let m = n - data[table + 5u + r * 3u];
        let at = data[table + 6u + r * 3u];
        let across = data[table + 7u + r * 3u];
        let word = addr(fmt_at(table), (at & 0xFFFFu) + m % across, (at >> 16u) + m / across).word * SCALE * SCALE + i % (SCALE * SCALE);
        scratch[word - prm(0u) * SCALE * SCALE] = atomicLoad(&vram[word]);
        if (OVER != 0u && prm(6u) != 0u) {
            scratch[word - prm(0u) * SCALE * SCALE + 3u * OVER] = atomicLoad(&vram[word + OVER]);
        }
        return;
    }
    let run = prm(3u) * SCALE * SCALE;
    let at = (i / run) * prm(2u) * SCALE * SCALE + i % run;
    scratch[at] = atomicLoad(&vram[prm(0u) * SCALE * SCALE + at]);
    if (OVER != 0u && prm(6u) != 0u) {
        scratch[at + 3u * OVER] = atomicLoad(&vram[prm(0u) * SCALE * SCALE + at + OVER]);
    }
}

@compute @workgroup_size(64)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = prm(0u) + gid.x + gid.y * 64u * 1024u;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = atomicLoad(&vram[i * SCALE * SCALE]);
}

// A first look at a shape for one sample (raster): false only when shade_at would find that the shape does not cover it. The same sums as there,
// with a little room; a half of an upright rectangle has rules of its own there, so it always goes on, as every other kind of shape does.
// Only for the batches that only add (ADD_ONLY): there 47.7 ms instead of 60.3 for the AMD chip inside a Ryzen at 2x (boss entry of 24/12); in the
// others it was measured with every kind of loop and gave nothing or cost up to a third.
fn may_cover(p: u32, px: f32, py: f32) -> bool {
    let kind = data[p + 1u] & 0xFFu;
    if (V_LINE && kind == 2u && SCALE > 1u && SMOOTH_LINES) {
        let lx0 = fat(p + 4u);
        let ly0 = fat(p + 5u);
        let lx1 = fat(p + 6u);
        let ly1 = fat(p + 7u);
        let lqx = px + 0.5 / f32(SCALE);
        let lqy = py + 0.5 / f32(SCALE);
        let major_x = abs(lx1 - lx0) >= abs(ly1 - ly0);
        let m0 = select(ly0, lx0, major_x) + 0.5;
        let n0 = select(lx0, ly0, major_x) + 0.5;
        let dm = select(ly1 - ly0, lx1 - lx0, major_x);
        let dn = select(lx1 - lx0, ly1 - ly0, major_x);
        let len = abs(dm);
        var u = select(lqy, lqx, major_x) - m0;
        if (dm < 0.0) {
            u = -u;
        }
        if (u < -0.501 || u >= max(len, 1.0) - 0.499) {
            return false;
        }
        var t = 0.0;
        if (len > 0.0) {
            t = clamp(u / len, 0.0, 1.0);
        }
        let off = select(lqx, lqy, major_x) - (n0 + dn * t);
        return off >= -0.501 && off < 0.501;
    }
    if (kind != 0u) {
        return true;
    }
    let x0 = fat(p + 4u);
    let y0 = fat(p + 5u);
    let x1 = fat(p + 6u);
    let y1 = fat(p + 7u);
    let x2 = fat(p + 8u);
    let y2 = fat(p + 9u);
    if ((y0 == y1 || y1 == y2 || y2 == y0) && (x0 == x1 || x1 == x2 || x2 == x0)) {
        return true;
    }
    let inv = fat(p + 10u);
    let s0 = cross2(x1 - px, y2 - py, x2 - px, y1 - py) * inv;
    let s1 = cross2(x2 - px, y0 - py, x0 - px, y2 - py) * inv;
    let c2 = cross2(x0 - px, y1 - py, x1 - px, y0 - py) * inv;
    return s0 >= -0.001 && s1 >= -0.001 && c2 >= -0.001;
}

@compute @workgroup_size(TILE, ROWS)
fn raster(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let group = wid.x + wid.y * 1024u;
    // with STRIPS or SPLIT the workgroups are the strips, TILE / 2 per tile
    let split = STRIPS || SPLIT;
    let index = select(group, group / (TILE / 2u), split);
    let strip = select(0u, group % (TILE / 2u), split);
    if (index >= prm(3u)) {
        return;
    }
    // A group of the batch's tiles (gpu.cpp group_tiles): prm 10 lists them (their places in the table), prm 3 is how many; 0: all
    var tile_index = index;
    if (prm(10u) != 0u) {
        tile_index = data[prm(10u) + index];
    }
    // per tile: (x | y << 16, start of its list), the next entry's start ends it; with STRIPS: (x | y << 16, start of each strip's list, end of the last)
    let tile = prm(0u) + tile_index * select(2u, TILE / 2u + 2u, STRIPS);
    let origin = data[tile];
    let at = tile + 1u + select(0u, strip, STRIPS);  // SPLIT: every strip walks its tile's one list
    let sx = (origin & 0xFFFFu) * TILE + lid.x;
    let sy = (origin >> 16u) * TILE + strip * 2u + lid.y;
    let x = i32(sx / SCALE);
    let y = i32(sy / SCALE);
    let k = (sy % SCALE) * SCALE + sx % SCALE;
    let px = f32(x) + f32(sx % SCALE) / f32(SCALE);
    let py = f32(y) + f32(sy % SCALE) / f32(SCALE);
    let first = uni(data[at]);
    let count = uni(data[at + select(2u, 1u, STRIPS)]) - first;
    let lists = prm(4u);
    let prims = prm(1u);
    let setups = prm(2u);
    snapshot_lo = prm(5u);
    snapshot_hi = prm(6u);
    snapshot_stride = max(prm(7u), 1u);
    snapshot_run = prm(8u);
    snapshot_inv = 1.0 / f32(snapshot_stride);
    let mips = prm(9u);
    // The set-up is read for every shape the pixel is in. Kept from the shape before when it was the same (until 22/12), its ~45 words
    // stayed in the chip's registers through the whole loop: on the AMD chip inside a Ryzen at 2x the battles drew 8 to 10% slower for it
    // (the effects batches have about one set-up for every two shapes anyway). Only the pixel's places in the frame and the depth buffer
    // (pix_fl, pix_zl) are kept from one set-up to the next.
    var last_setup = 0xFFFFFFFFu;
    if (ADD_ONLY) {
        var i = 0u;
        while (i < count) {
            // a run: the next shapes of the list with one set-up, at most 32; which of them may cover this sample goes into `mask`
            var mask = 0u;
            var si = 0u;
            var j = 0u;
            loop {
                let h = first + i + j;
                let p = uni(prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS);
                let sj = uni(data[p]);
                if (j == 0u) {
                    si = sj;
                } else if (sj != si) {
                    break;
                }
                let lo = data[p + 2u];
                let hi = data[p + 3u];
                if (x >= i32(lo & 0xFFFFu) && y >= i32(lo >> 16u) && x <= i32(hi & 0xFFFFu) && y <= i32(hi >> 16u)) {
                    if (may_cover(p, px, py)) {
                        mask = mask | (1u << j);
                    }
                }
                j = j + 1u;
                if (j >= 32u || i + j >= count) {
                    break;
                }
            }
            let from_ = first + i;
            i = i + j;
            if (mask == 0u) {
                continue;
            }
            let sa = setups + uni(si) * SETUP_WORDS;
            if (si != last_setup) {
                pix_fl = addr(fmt_at(sa + 30u), u32(x), u32(y));
                pix_zl = addr(fmt_at(sa + 35u), u32(x), u32(y));
                last_setup = si;
            }
            var s = load_setup(sa);
            if (HAS_MIP && mips != 0xFFFFFFFFu) {
                s.mip_at = mips + uni(si) * MIP_WORDS;
                s.mip = data[s.mip_at];
            }
            while (mask != 0u) {
                let h = from_ + firstTrailingBit(mask);
                mask = mask & (mask - 1u);
                shade_at(prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS, s, x, y, k, px, py);
            }
        }
        add_end(pix_fl, k);
        return;
    }
    for (var i = 0u; i < count; i = i + 1u) {
        let h = first + i;
        let p = uni(prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS);
        let si = data[p];
        let sa = setups + si * SETUP_WORDS;
        if (si != last_setup) {
            pix_fl = addr(fmt_at(sa + 30u), u32(x), u32(y));
            pix_zl = addr(fmt_at(sa + 35u), u32(x), u32(y));
            last_setup = si;
        }
        let lo = data[p + 2u];
        let hi = data[p + 3u];
        if (x < i32(lo & 0xFFFFu) || y < i32(lo >> 16u) || x > i32(hi & 0xFFFFu) || y > i32(hi >> 16u)) {
            continue;
        }
        var s = load_setup(sa);
        if (HAS_MIP && mips != 0xFFFFFFFFu) {
            s.mip_at = mips + si * MIP_WORDS;
            s.mip = data[s.mip_at];
        }
        shade_at(p, s, x, y, k, px, py);
    }
}

// The light program (27/12): tiles all of whose shapes are of the plain kinds that make up nearly all of a 3D picture and its effects (gpu.cpp
// light_shape: triangles and sprites, without a texture or with a decoded, bilinear, modulated one, drawn on a 24- or 32-bit picture, no
// destination alpha test, no mipmap levels, no 2D art). The same sums as shade_at, sample and plot, in one place and in the same order, so the
// pictures are the same to the bit; what makes it light is what is not there: a shape's words are read four at a time (data4) instead of one by
// one, its set-up is three such reads (light_setups in gpu.cpp) instead of forty words, whether it is half of an upright rectangle or a cell of a
// sheet is worked out once by the processor instead of at every sample, and the sample's colour and depth stay in registers from one shape to
// the next and are written once at the end. Final Fantasy X's spells lay up to 130 layers of smoke and glow one over another: Demi's took
// 1.6 ms for a sixth of the screen on an RTX 4090 at 4x and half of that here.
override L_TEX: bool = true;      // some shape has a texture
override L_FOG: bool = true;      // some shape has fog
override L_MIN: bool = true;      // some texture may be smaller than the samples (MIN_FILTER)
override L_CELL: bool = true;     // some shape is a cell of a sheet (cell_box)
override L_RECT: bool = true;     // some shape is half of an upright rectangle at one depth (shade_at's `rect`)
override L_SPRITE: bool = true;   // some shape is a sprite
override L_COPY: bool = true;     // some shape reads the picture the GS draws, at its full size (upscaled_source)
override L_RAW: bool = true;      // some texture is read as it lies in the upper byte of a picture (PSMT8H, PSMT4HL, PSMT4HH), through its palette
override L_NEAR: bool = true;     // some texture is read without a filter
override L_ADD: bool = false;     // the shapes only add light (ADD_ONLY): summed here, and the picture gets the sum at the end (add_end)
override L_WEIGHT: u32 = 0u;      // how third_weight rounds: 1 as NVIDIA's compiler does it in shade_at (gpu.cpp)
const LIGHT_RECT: u32 = 0x10000u;      // word 1 of a record (gpu.cpp kLightRect, kLightCell, kLightNearest)
const LIGHT_CELL: u32 = 0x20000u;
const LIGHT_NEAREST: u32 = 0x40000u;   // (a copy read without a filter)

// (z_at with the depth of the first corner at hand)
fn z_from(z0: u32, d: f32) -> u32 {
    let step = floor(d);
    if (step >= 0.0) {
        return z0 + u32(min(step, f32(0xFFFFFFFFu - z0)));
    }
    return z0 - u32(min(-step, f32(z0)));
}

fn bytes4(c: u32) -> vec4<f32> {
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

// The third weight: 1.0 - w0 - w1 in shade_at, where the compiler of NVIDIA's driver takes the division out (1 - (k0 + k1) / area, one rounding fewer).
// Written out that way here (L_WEIGHT) the pictures are the same to the bit on its cards (27/12); left to the compiler, a point in a hundred thousand
// came out one step of 255 off.
fn third_weight(w0: f32, w1: f32, k0: f32, k1: f32, inv: f32) -> f32 {
    if (L_WEIGHT == 1u) {
        return fma(-(k0 + k1), inv, 1.0);
    }
    return 1.0 - w0 - w1;
}

// One bilinear read of a decoded texture (sample and fetch_at): `size` and `mu`, `mv`, `dec` as light_setups has them
fn light_tap(uin: f32, vin: f32, modes: u32, size: u32, mu: u32, mv: u32, dec: u32) -> u32 {
    let hd = (dec >> 28u) & 7u;   // (an HD texture has 2^hd texels for each of the game's)
    let tw = (size & 0xFFu) + hd;
    let th = ((size >> 8u) & 0xFFu) + hd;
    let u = uin * f32(1u << hd) - 0.5;
    let v = vin * f32(1u << hd) - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let wu = (modes >> 24u) & 3u;
    let wv = (modes >> 26u) & 3u;
    let low = (1u << hd) - 1u;
    let lo = vec2<u32>(select((mu & 0xFFFFu) << hd, ((mu & 0xFFFFu) << hd) | low, wu == 3u), select((mv & 0xFFFFu) << hd, ((mv & 0xFFFFu) << hd) | low, wv == 3u));
    let hi = vec2<u32>(select((((mu >> 16u) + 1u) << hd) - 1u, (mu >> 16u) << hd, wu == 3u), select((((mv >> 16u) + 1u) << hd) - 1u, (mv >> 16u) << hd, wv == 3u));
    let xa = u32(wrap_coord(x0, 1 << tw, wu, lo.x, hi.x));
    let xb = u32(wrap_coord(x0 + 1, 1 << tw, wu, lo.x, hi.x));
    let ya = (dec & 0x0FFFFFFFu) + (u32(wrap_coord(y0, 1 << th, wv, lo.y, hi.y)) << tw);
    let yb = (dec & 0x0FFFFFFFu) + (u32(wrap_coord(y0 + 1, 1 << th, wv, lo.y, hi.y)) << tw);
    let end = arrayLength(&decoded) - 1u;
    return blend4(decoded[min(ya + xa, end)], decoded[min(ya + xb, end)], decoded[min(yb + xa, end)], decoded[min(yb + xb, end)], u - f32(x0), v - f32(y0));
}

// The texel at a place, without a filter (sample and fetch), of a decoded or HD texture
fn light_near(uin: f32, vin: f32, modes: u32, size: u32, mu: u32, mv: u32, dec: u32) -> u32 {
    let hd = (dec >> 28u) & 7u;
    let tw = (size & 0xFFu) + hd;
    let th = ((size >> 8u) & 0xFFu) + hd;
    let wu = (modes >> 24u) & 3u;
    let wv = (modes >> 26u) & 3u;
    let low = (1u << hd) - 1u;
    let lo = vec2<u32>(select((mu & 0xFFFFu) << hd, ((mu & 0xFFFFu) << hd) | low, wu == 3u), select((mv & 0xFFFFu) << hd, ((mv & 0xFFFFu) << hd) | low, wv == 3u));
    let hi = vec2<u32>(select((((mu >> 16u) + 1u) << hd) - 1u, (mu >> 16u) << hd, wu == 3u), select((((mv >> 16u) + 1u) << hd) - 1u, (mv >> 16u) << hd, wv == 3u));
    let x = u32(wrap_coord(nearest(uin * f32(1u << hd)), 1 << tw, wu, lo.x, hi.x));
    let y = u32(wrap_coord(nearest(vin * f32(1u << hd)), 1 << th, wv, lo.y, hi.y));
    return decoded[min((dec & 0x0FFFFFFFu) + (y << tw) + x, arrayLength(&decoded) - 1u)];
}

// One texel of a texture in the upper byte of a picture: `how` is its palette's first colour | shift << 24 | 0x40000000 for a 4-bit one
fn light_raw_tap(page: u32, n: u32, k: u32, how: u32) -> u32 {
    let word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    var raw = 0u;
    if (in_snapshot(word)) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = atomicLoad(&vram[word * SCALE * SCALE + k]);
    }
    return clut[(how & 0xFFFFFFu) + ((raw >> ((how >> 24u) & 31u)) & select(0xFFu, 0xFu, (how & 0x40000000u) != 0u))];
}

fn light_raw(uin: f32, vin: f32, modes: u32, size: u32, mu: u32, mv: u32, s2: vec4<u32>, k: u32, point: bool) -> u32 {
    let tw = size & 0xFFu;
    let th = (size >> 8u) & 0xFFu;
    let wu = (modes >> 24u) & 3u;
    let wv = (modes >> 26u) & 3u;
    let u = uin - 0.5;
    let v = vin - 0.5;
    var x0 = i32(floor(u));
    var y0 = i32(floor(v));
    if (point) {
        x0 = nearest(uin);
        y0 = nearest(vin);
    }
    let xa = u32(wrap_coord(x0, 1 << tw, wu, mu & 0xFFFFu, mu >> 16u));
    let ya = u32(wrap_coord(y0, 1 << th, wv, mv & 0xFFFFu, mv >> 16u));
    let pxa = (xa >> 6u) * 8192u + s2.y;
    let pya = (ya >> 5u) * s2.z * 8192u;
    let nxa = spread_x(xa);
    let nya = spread_y(ya);
    let t00 = light_raw_tap(pxa + pya, nxa | nya, k, s2.w);
    if (point) {
        return t00;
    }
    let xb = u32(wrap_coord(x0 + 1, 1 << tw, wu, mu & 0xFFFFu, mu >> 16u));
    let yb = u32(wrap_coord(y0 + 1, 1 << th, wv, mv & 0xFFFFu, mv >> 16u));
    let pxb = (xb >> 6u) * 8192u + s2.y;
    let pyb = (yb >> 5u) * s2.z * 8192u;
    let nxb = spread_x(xb);
    let nyb = spread_y(yb);
    return blend4(t00, light_raw_tap(pxb + pya, nxb | nya, k, s2.w), light_raw_tap(pxa + pyb, nxa | nyb, k, s2.w), light_raw_tap(pxb + pyb, nxb | nyb, k, s2.w), u - f32(x0), v - f32(y0));
}

// A read of a texture that is not the picture itself: as it lies in the memory, without a filter, or between four decoded texels
fn light_texel(u: f32, v: f32, modes: u32, s1: vec4<u32>, s2: vec4<u32>, k: u32, point: bool, raw: bool) -> u32 {
    if (L_RAW && raw) {
        return light_raw(u, v, modes, s1.x, s1.y, s1.z, s2, k, L_NEAR && point);
    }
    if (L_NEAR && point) {
        return light_near(u, v, modes, s1.x, s1.y, s1.z, s1.w);
    }
    return light_tap(u, v, modes, s1.x, s1.y, s1.z, s1.w);
}

// One sample of the picture (tap32 and convert): `like` is the alpha of a 24-bit texel | 256 with none for black | 512 for a 24-bit one
fn light_copy_tap(page: u32, n: u32, k: u32, like: u32) -> u32 {
    let word = ((page + (n << 2u)) & 0x3FFFFFu) >> 2u;
    var raw = 0u;
    if (in_snapshot(word)) {
        raw = scratch[(word - snapshot_lo) * SCALE * SCALE + k];
    } else {
        raw = atomicLoad(&vram[word * SCALE * SCALE + k]);
    }
    if ((like & 512u) == 0u) {
        return raw;
    }
    raw = raw & 0xFFFFFFu;
    return raw | select((like & 0xFFu) << 24u, 0u, (like & 256u) != 0u && raw == 0u);
}

// A read of the picture the GS draws, between its own samples (sample_upscaled) or, `nearest`, the texel's sample at this sample's place (fetch)
fn light_copy(uin: f32, vin: f32, modes: u32, size: u32, mu: u32, mv: u32, s2: vec4<u32>, k: u32, point: bool) -> u32 {
    let tw = size & 0xFFu;
    let th = (size >> 8u) & 0xFFu;
    let wu = (modes >> 24u) & 3u;
    let wv = (modes >> 26u) & 3u;
    let n = i32(SCALE);
    var x0 = 0;
    var y0 = 0;
    var x1 = 0;
    var y1 = 0;
    var fx = 0.0;
    var fy = 0.0;
    if (point) {
        x0 = nearest(uin) * n;
        y0 = nearest(vin) * n;
    } else {
        let u = uin * f32(SCALE) - 0.5;
        let v = vin * f32(SCALE) - 0.5;
        x0 = i32(floor(u));
        y0 = i32(floor(v));
        fx = u - f32(x0);
        fy = v - f32(y0);
    }
    x1 = x0 + 1;
    y1 = y0 + 1;
    let tx0 = select(x0 / n, (x0 - n + 1) / n, x0 < 0);
    let tx1 = select(x1 / n, (x1 - n + 1) / n, x1 < 0);
    let ty0 = select(y0 / n, (y0 - n + 1) / n, y0 < 0);
    let ty1 = select(y1 / n, (y1 - n + 1) / n, y1 < 0);
    let xa = u32(wrap_coord(tx0, 1 << tw, wu, mu & 0xFFFFu, mu >> 16u));
    let xb = u32(wrap_coord(tx1, 1 << tw, wu, mu & 0xFFFFu, mu >> 16u));
    let ya = u32(wrap_coord(ty0, 1 << th, wv, mv & 0xFFFFu, mv >> 16u));
    let yb = u32(wrap_coord(ty1, 1 << th, wv, mv & 0xFFFFu, mv >> 16u));
    let pxa = (xa >> 6u) * 8192u + s2.y;
    let pxb = (xb >> 6u) * 8192u + s2.y;
    let pya = (ya >> 5u) * s2.z * 8192u;
    let pyb = (yb >> 5u) * s2.z * 8192u;
    let nxa = spread_x(xa);
    let nxb = spread_x(xb);
    let nya = spread_y(ya);
    let nyb = spread_y(yb);
    if (point) {
        if (OVER != 0u) {
            tap_over = over_open(tap32_over(pxa + pya, nxa | nya, k));
        }
        return light_copy_tap(pxa + pya, nxa | nya, k, s2.w);
    }
    let ka = u32(x0 - tx0 * n);
    let kb = u32(x1 - tx1 * n);
    let ra = u32(y0 - ty0 * n) * SCALE;
    let rb = u32(y1 - ty1 * n) * SCALE;
    if (OVER != 0u) {
        tap_over = over_mix(tap32_over(pxa + pya, nxa | nya, ra + ka), tap32_over(pxb + pya, nxb | nya, ra + kb), tap32_over(pxa + pyb, nxa | nyb, rb + ka),
                            tap32_over(pxb + pyb, nxb | nyb, rb + kb), fx, fy);
    }
    return blend4(light_copy_tap(pxa + pya, nxa | nya, ra + ka, s2.w), light_copy_tap(pxb + pya, nxb | nya, ra + kb, s2.w),
                  light_copy_tap(pxa + pyb, nxa | nyb, rb + ka, s2.w), light_copy_tap(pxb + pyb, nxb | nyb, rb + kb, s2.w), fx, fy);
}

@compute @workgroup_size(TILE, TILE)
fn raster_light(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let index = wid.x + wid.y * 1024u;
    if (index >= prm(3u)) {
        return;
    }
    var tile_index = index;
    if (prm(10u) != 0u) {   // (a group of the batch's tiles: see raster)
        tile_index = data[prm(10u) + index];
    }
    let tile = prm(0u) + tile_index * 2u;
    let origin = data[tile];
    let first = uni(data[tile + 1u]);
    let last = uni(data[tile + 3u]);
    if (first >= last) {
        return;
    }
    let sx = (origin & 0xFFFFu) * TILE + lid.x;
    let sy = (origin >> 16u) * TILE + lid.y;
    let x = i32(sx / SCALE);
    let y = i32(sy / SCALE);
    let k = (sy % SCALE) * SCALE + sx % SCALE;
    let cx = f32(x);
    let cy = f32(y);
    let px = cx + f32(sx % SCALE) / f32(SCALE);
    let py = cy + f32(sy % SCALE) / f32(SCALE);
    if (L_COPY || L_RAW) {   // (the copy of the picture as it was before the batch: snapshot_batch)
        snapshot_lo = prm(5u);
        snapshot_hi = prm(6u);
        snapshot_stride = max(prm(7u), 1u);
        snapshot_run = prm(8u);
        snapshot_inv = 1.0 / f32(snapshot_stride);
    }
    let lists = prm(4u);
    let prims = prm(1u) / 4u;
    let setups = prm(11u) / 4u;
    // the frame and the depth buffer are the same for every shape of a batch (its key, draw in gpu.cpp) and do not share memory (light_batch)
    let fl = addr(fmt_at(prm(2u) + 30u), u32(x), u32(y));
    let zl = addr(fmt_at(prm(2u) + 35u), u32(x), u32(y));
    let frame_at = fl.word * SCALE * SCALE + k;
    let depth_at = zl.word * SCALE * SCALE + k;
    var frame_was = 0u;
    if (!L_ADD) {
        frame_was = atomicLoad(&vram[frame_at]);
    }
    let depth_was = (atomicLoad(&vram[depth_at]) >> zl.shift) & zl.mask;
    var frame = frame_was;
    var lit_was = 0u;   // the light above 255 under the sample (OVER)
    if (OVER != 0u && !L_ADD) {
        lit_was = atomicLoad(&vram[frame_at + OVER]);
    }
    var lit = over_open(lit_was);
    var depth = depth_was;
    for (var h = first; h < last; h = h + 1u) {
        let p = uni(prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * (PRIM_WORDS / 4u));
        let r0 = data4[p];
        if (x < i32(r0.z & 0xFFFFu) || y < i32(r0.z >> 16u) || x > i32(r0.w & 0xFFFFu) || y > i32(r0.w >> 16u)) {
            continue;
        }
        let r1 = bitcast<vec4<f32>>(data4[p + 1u]);   // x0 y0 x1 y1 (a sprite: x y width height)
        let r2 = data4[p + 2u];                       // x2 y2 1/area fog
        let r6 = data4[p + 6u];                       // depth, its steps, the edges that count (and the cell)
        let sprite = L_SPRITE && (r0.y & 0xFFu) != 0u;
        let rect = L_RECT && (r0.y & LIGHT_RECT) != 0u;
        let copy = L_COPY && (r0.y & 0x100u) != 0u;
        let x2 = bitcast<f32>(r2.x);
        let y2 = bitcast<f32>(r2.y);
        let inv = bitcast<f32>(r2.z);
        var w0 = 0.0;
        var w1 = 0.0;
        var k0 = 0.0;   // (the first two weights before the division by the area)
        var k1 = 0.0;
        var ux = 0.0;   // (a sprite's sample)
        var uy = 0.0;
        if (sprite) {   // (shade_at, a sprite that is not 2D art: covered as on the console, read at the sample's own place within it)
            let ex = r1.x + r1.z;
            let ey = r1.y + r1.w;
            if (cx < min(r1.x, ex) || cx >= max(r1.x, ex) || cy < min(r1.y, ey) || cy >= max(r1.y, ey)) {
                continue;
            }
            let centre = 0.5 / f32(SCALE) - 0.5;
            ux = px + centre;
            uy = py + centre;
            if (!copy) {
                let ax = ceil(min(r1.x, ex));
                let ay = ceil(min(r1.y, ey));
                ux = clamp(ux, ax, max(ax, ceil(max(r1.x, ex)) - 1.0));
                uy = clamp(uy, ay, max(ay, ceil(max(r1.y, ey)) - 1.0));
            }
            if (r1.z != 0.0) {
                w0 = (ux - r1.x) / r1.z;
            }
            if (r1.w != 0.0) {
                w1 = (uy - r1.y) / r1.w;
            }
        } else if (rect) {   // (shade_at: the console pixel's centre decides on the rectangle's own edges, the sample on the diagonal)
            let lo = vec2<f32>(min(r1.x, min(r1.z, x2)), min(r1.y, min(r1.w, y2)));
            let hi = vec2<f32>(max(r1.x, max(r1.z, x2)), max(r1.y, max(r1.w, y2)));
            if (cx < lo.x || cx >= hi.x || cy < lo.y || cy >= hi.y) {
                continue;
            }
            let inside = px >= lo.x && px < hi.x && py >= lo.y && py < hi.y;
            var qx = select(cx, px, inside);
            var qy = select(cy, py, inside);
            let e0 = cross2(r1.z - qx, y2 - qy, x2 - qx, r1.w - qy) * inv;
            let e1 = cross2(x2 - qx, r1.y - qy, r1.x - qx, y2 - qy) * inv;
            let e2 = cross2(r1.x - qx, r1.w - qy, r1.z - qx, r1.y - qy) * inv;
            if (!(r1.z == x2 || r1.w == y2 || edge_in(e0, r6.w & 1u)) || !(x2 == r1.x || y2 == r1.y || edge_in(e1, r6.w & 2u)) ||
                !(r1.x == r1.z || r1.y == r1.w || edge_in(e2, r6.w & 4u))) {
                continue;
            }
            if (EDGE_CLAMP && !copy) {
                let ax = ceil(lo.x);
                let ay = ceil(lo.y);
                qx = clamp(qx, ax, max(ax, ceil(hi.x) - 1.0));
                qy = clamp(qy, ay, max(ay, ceil(hi.y) - 1.0));
            }
            k0 = cross2(r1.z - qx, y2 - qy, x2 - qx, r1.w - qy);
            k1 = cross2(x2 - qx, r1.y - qy, r1.x - qx, y2 - qy);
            w0 = k0 * inv;
            w1 = k1 * inv;
        } else {
            k0 = cross2(r1.z - px, y2 - py, x2 - px, r1.w - py);
            k1 = cross2(x2 - px, r1.y - py, r1.x - px, y2 - py);
            w0 = k0 * inv;
            w1 = k1 * inv;
            let e2 = cross2(r1.x - px, r1.w - py, r1.z - px, r1.y - py) * inv;
            if (!edge_in(w0, r6.w & 1u) || !edge_in(w1, r6.w & 2u) || !edge_in(e2, r6.w & 4u)) {
                continue;
            }
        }
        let s = setups + r0.x * 3u;
        let s0 = data4[s];   // flags, modes, frame mask, highest depth
        let flags = s0.x;
        let modes = s0.y;
        let w2 = third_weight(w0, w1, k0, k1, inv);
        // the depth first: it is in a register, and the shape's other words are read only for what shows
        var z = r6.x;
        if (!sprite) {
            z = z_from(r6.x, sum2(bitcast<f32>(r6.y), bitcast<f32>(r6.z), w1, w2));
        }
        z = min(z, s0.w);
        let zte = (flags & F_ZTE) != 0u;
        if (zte) {
            let ztst = (modes >> 8u) & 3u;
            let old = depth & s0.w;
            if ((ztst == 2u && z < old) || (ztst == 3u && z <= old)) {
                continue;
            }
        }
        let s1 = data4[s + 1u];   // size | alpha reference << 16 | FIX << 24, clamp u, clamp v, decoded texture
        let r3 = data4[p + 3u];   // three colours, s0
        var c: vec4<f32>;
        if (sprite) {
            c = bytes4(r3.y);
        } else {
            c = bary4(bytes4(r3.x), bytes4(r3.y), bytes4(r3.z), w1, w2);
        }
        var r = i32(c.x);
        var g = i32(c.y);
        var b = i32(c.z);
        var a = i32(c.w);
        var over = vec3<i32>(0);
        tap_over = vec3<i32>(0);
        if (L_TEX && (flags & F_TME) != 0u) {
            let r4 = bitcast<vec4<f32>>(data4[p + 4u]);   // t0 q0 s1 t1
            let r5 = bitcast<vec4<f32>>(data4[p + 5u]);   // q1 s2 t2 q2
            let t0 = vec3<f32>(bitcast<f32>(r3.w), r4.x, r4.y);
            let t1 = vec3<f32>(r4.z, r4.w, r5.x);
            let t2 = r5.yzw;
            var t: vec3<f32>;
            if (sprite) {
                t = vec3<f32>(lerp1(t0.x, t1.x, w0), lerp1(t0.y, t1.y, w1), t1.z);
                if (L_COPY && SELF_SHIFT_FINE && (r0.y & 0x400u) != 0u) {   // (shade_at: the frame blended with itself moved by a few pixels)
                    t.x = min(px + (t.x / 16.0 - ux) / f32(SCALE), max(r1.x, r1.x + r1.z) - 1.0 / f32(SCALE)) * 16.0;
                    t.y = min(py + (t.y / 16.0 - uy) / f32(SCALE), max(r1.y, r1.y + r1.w) - 1.0 / f32(SCALE)) * 16.0;
                }
            } else {
                t = weighted4(vec4<f32>(t0, 0.0), vec4<f32>(t1, 0.0), vec4<f32>(t2, 0.0), w0, w1, w2).xyz;
            }
            let size = vec2<f32>(f32(1u << (s1.x & 0xFFu)), f32(1u << ((s1.x >> 8u) & 0xFFu)));
            var u: f32;
            var v: f32;
            var taps = 1u;
            let point = L_NEAR && (flags & F_BILINEAR) == 0u;
            var dx = vec2<f32>(0.0);
            var dy = vec2<f32>(0.0);
            if ((flags & F_FST) != 0u) {
                u = t.x / 16.0;
                v = t.y / 16.0;
            } else {
                var q = t.z;
                if (q == 0.0) {
                    q = 1.0;
                }
                let nu = t.x / q;
                let nv = t.y / q;
                u = nu * size.x;
                v = nv * size.y;
                if (L_MIN && MIN_FILTER && !sprite && !rect && !copy && !point && !(L_CELL && (r0.y & LIGHT_CELL) != 0u)) {   // (shade_at: the texture's change from one sample to the next)
                    let dw0 = vec2<f32>(r1.w - y2, x2 - r1.z) * inv;
                    let dw1 = vec2<f32>(y2 - r1.y, r1.x - x2) * inv;
                    let dw2 = -dw0 - dw1;
                    let dsx = t0 * dw0.x + t1 * dw1.x + t2 * dw2.x;
                    let dsy = t0 * dw0.y + t1 * dw1.y + t2 * dw2.y;
                    let part = size / (q * q * f32(SCALE));
                    dx = (dsx.xy * q - t.xy * dsx.z) * part;
                    dy = (dsy.xy * q - t.xy * dsy.z) * part;
                    if (max(max(abs(dx.x), abs(dx.y)), max(abs(dy.x), abs(dy.y))) > 1.0) {
                        taps = 4u;
                    }
                }
            }
            if (L_CELL && (r0.y & LIGHT_CELL) != 0u) {   // (sample: a cell's reads stay on its texels)
                let lo = vec2<f32>(f32((r6.w >> 4u) & 127u), f32((r6.w >> 11u) & 127u)) * 16.0;
                let hi = vec2<f32>(f32((r6.w >> 18u) & 127u), f32(r6.w >> 25u)) * 16.0;
                let first_ = select(0.5, 0.0, point);
                let last_ = select(0.5, 0.004, point);
                u = clamp(u, lo.x + first_, hi.x - last_);
                v = clamp(v, lo.y + first_, hi.y - last_);
            }
            let raw = L_RAW && s1.w == 0xFFFFFFFFu;
            var s2 = vec4<u32>(0u);
            if (copy || raw) {
                s2 = data4[s + 2u];
            }
            var texel = 0u;
            if (copy) {
                texel = light_copy(u, v, modes, s1.x, s1.y, s1.z, s2, k, (r0.y & LIGHT_NEAREST) != 0u);
            } else if (!L_MIN || taps == 1u) {
                texel = light_texel(u, v, modes, s1, s2, k, point, raw);
            } else {
                var acc = vec3<f32>(0.0);
                for (var j = 0u; j < 4u; j = j + 1u) {
                    let o = dx * select(-0.25, 0.25, (j & 1u) != 0u) + dy * select(-0.25, 0.25, (j & 2u) != 0u);
                    let one = light_texel(u + o.x, v + o.y, modes, s1, s2, k, false, raw);
                    acc = acc + unpack4(one).xyz;
                    if (j == 0u) {
                        texel = one;
                    }
                }
                let m = vec3<u32>(clamp(acc / 4.0 + vec3<f32>(0.5), vec3<f32>(0.0), vec3<f32>(255.0)));
                texel = m.x | (m.y << 8u) | (m.z << 16u) | (texel & 0xFF000000u);
            }
            let tc = vec4<i32>(i32(texel & 0xFFu), i32((texel >> 8u) & 0xFFu), i32((texel >> 16u) & 0xFFu), i32(texel >> 24u));
            if (OVER != 0u) {
                if ((modes & 0x300000u) == 0u) {
                    over = max((((tc.xyz + tap_over) * vec3<i32>(r, g, b)) >> vec3<u32>(7u)) - min((tc.xyz * vec3<i32>(r, g, b)) >> vec3<u32>(7u), vec3<i32>(255)), vec3<i32>(0));
                } else {
                    over = tap_over;
                }
            }
            if ((modes & 0x300000u) == 0u) {
                r = clamp255((tc.x * r) >> 7u);
                g = clamp255((tc.y * g) >> 7u);
                b = clamp255((tc.z * b) >> 7u);
                if ((flags & F_TCC) != 0u) {
                    a = clamp255((tc.w * a) >> 7u);
                }
            } else {   // (decal)
                r = tc.x;
                g = tc.y;
                b = tc.z;
                if ((flags & F_TCC) != 0u) {
                    a = tc.w;
                }
            }
        }
        if (L_FOG && (flags & F_FGE) != 0u) {
            var f = f32((r2.w >> 8u) & 0xFFu);
            if (!sprite) {
                f = bary1(f32(r2.w & 0xFFu), f, f32((r2.w >> 16u) & 0xFFu), w1, w2);
            }
            let fog = i32(f);
            let colour = data4[s + 2u].x;
            r = (fog * r + (255 - fog) * i32(colour & 0xFFu)) >> 8u;
            g = (fog * g + (255 - fog) * i32((colour >> 8u) & 0xFFu)) >> 8u;
            b = (fog * b + (255 - fog) * i32((colour >> 16u) & 0xFFu)) >> 8u;
            over = (over * fog) >> vec3<u32>(8u);
        }
        // the tests and the mixing, as plot does them
        var write_fb = true;
        var write_z = zte && (flags & F_ZMSK) == 0u;
        var keep = s0.z | ~fl.mask;
        let aref = (s1.x >> 16u) & 0xFFu;
        if ((flags & F_ATE) != 0u) {
            let av = u32(a);
            var ok = false;
            switch modes & 7u {
                case 0u {
                    ok = false;
                }
                case 1u {
                    ok = true;
                }
                case 2u {
                    ok = av < aref;
                }
                case 3u {
                    ok = av <= aref;
                }
                case 4u {
                    ok = av == aref;
                }
                case 5u {
                    ok = av >= aref;
                }
                case 6u {
                    ok = av > aref;
                }
                default {
                    ok = av != aref;
                }
            }
            if (!ok) {
                let fail = (modes >> 4u) & 3u;
                if (fail == 0u) {
                    continue;
                }
                write_fb = fail != 2u;
                write_z = write_z && fail == 2u;
                if (fail == 3u) {
                    keep = keep | 0xFF000000u;
                }
            }
            if (SOFT_EDGE_Z > 0u && write_z && (flags & F_ABE) != 0u && a < i32(SOFT_EDGE_Z) && aref <= 0x10u && (modes & 6u) == 6u && ((modes >> 12u) & 0xFFu) == 0x44u) {
                write_z = false;
            }
        }
        if (L_ADD) {
            if (write_fb) {
                add_sum = add_sum + ((vec3<i32>(r, g, b) * select(i32(s1.x >> 24u), a, ((modes >> 16u) & 3u) == 0u)) >> vec3<u32>(7u));
                if (OVER != 0u) {
                    add_over = add_over + ((over * select(i32(s1.x >> 24u), a, ((modes >> 16u) & 3u) == 0u)) >> vec3<u32>(7u));
                }
            }
            continue;
        }
        if (write_fb) {
            if ((flags & F_ABE) != 0u) {
                let cs = vec3<i32>(r, g, b);
                let cd = vec3<i32>(i32(frame & 0xFFu), i32((frame >> 8u) & 0xFFu), i32((frame >> 16u) & 0xFFu));
                let ma = (modes >> 12u) & 3u;
                let mb = (modes >> 14u) & 3u;
                let mc = (modes >> 16u) & 3u;
                let md = (modes >> 18u) & 3u;
                var f = i32(s1.x >> 24u);
                if (mc == 0u) {
                    f = a;
                } else if (mc == 1u) {
                    f = select(i32(frame >> 24u), 0x80, fl.mask != 0xFFFFFFFFu);
                }
                let va = select(select(vec3<i32>(0), cd, ma == 1u), cs, ma == 0u);
                let vb = select(select(vec3<i32>(0), cd, mb == 1u), cs, mb == 0u);
                let vd = select(select(vec3<i32>(0), cd, md == 1u), cs, md == 0u);
                let o = clamp((((va - vb) * f) >> vec3<u32>(7u)) + vd, vec3<i32>(0), vec3<i32>(255));
                if (OVER != 0u) {
                    let oa = select(select(vec3<i32>(0), lit, ma == 1u), over, ma == 0u);
                    let ob = select(select(vec3<i32>(0), lit, mb == 1u), over, mb == 0u);
                    let od = select(select(vec3<i32>(0), lit, md == 1u), over, md == 0u);
                    over = clamp((((va + oa - vb - ob) * f) >> vec3<u32>(7u)) + vd + od - o, vec3<i32>(0), vec3<i32>(1023));
                }
                r = o.x;
                g = o.y;
                b = o.z;
            }
            if (OVER != 0u && (keep & 0xFFFFFFu) == 0u) {
                lit = over;
            }
            frame = ((u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (u32(a & 0xFF) << 24u)) & ~keep) | (frame & keep);
        }
        if (write_z) {
            depth = z & zl.mask;
        }
    }
    if (L_ADD) {
        add_end(fl, k);
        return;
    }
    if (frame != frame_was) {
        atomicStore(&vram[frame_at], frame);
    }
    if (OVER != 0u) {
        let now = over_pack(lit);
        if (now != lit_was) {
            atomicStore(&vram[frame_at + OVER], now);
        }
    }
    let flip = depth ^ depth_was;
    if (flip != 0u) {
        atomicXor(&vram[depth_at], flip << zl.shift);
    }
}
