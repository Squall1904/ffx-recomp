const SHARPNESS: f32 = 0.14;
// Smooth edges: how slanted an edge must be (smaller direction part / larger one) and how far along it the blend may reach.
const EDGE_SLANT: f32 = 0.04;
const EDGE_REACH: f32 = 6.0;
// Temporal anti-aliasing (option bit 3): how much of the previous picture is mixed into this one, after it is kept within the colours
// around the pixel in this picture (so a moving thing leaves no trail).
const TEMPORAL_MIX: f32 = 0.5;

struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    blend: u32,
    out_width: u32,
    out_height: u32,
    options: u32,
    hdr: vec4<f32>,   // (gpu.cpp hdr_words) how far highlights go and how bright white is, against the screen's white; -, -
}

@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> blit: Blit;
// the picture the looks read: this one, or the previous one for the temporal anti-aliasing (blit.blend bit 1: there is one, the same size)
var<private> base_now: u32;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}

fn texel(base: u32, x: i32, y: i32) -> vec4<f32> {
    let cx = u32(clamp(x, 0, i32(blit.width) - 1));
    let cy = u32(clamp(y, 0, i32(blit.height) - 1));
    // SMAA (option bit 4): the pictures are the smaa_blend results (current and previous are places in smaa_view)
    if ((blit.options & 16u) != 0u) { return unpack4x8unorm(smaa_view[base + cy * blit.width + cx]); }
    return unpack4x8unorm(pixels[base + cy * blit.width + cx]);
}

// Three ways to enlarge the picture to the window (bit 2 below). Sharp (the default of bit 1 = 0): every PS2 pixel stays a hard square and only
// its border blends, the way an emulator shows it. Soft (bit 1): a plain smooth blend between neighbouring pixels everywhere,
// which is closest to what a TV did to the picture. Sharp (bit 2): see sharp_scene.
fn sample(base: u32, uv: vec2<f32>) -> vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let t = uv * size;
    var p: vec2<f32>;
    if ((blit.options & 6u) != 0u) {
        p = t - 0.5;
    } else {
        let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
        let d = fract(t) - 0.5;
        let region = 0.5 - 0.5 / scale;
        p = floor(t) + (d - clamp(d, -region, region)) * scale;
    }
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(texel(base, x, y), texel(base, x + 1, y), f.x);
    let bottom = mix(texel(base, x, y + 1), texel(base, x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

fn scene(uv: vec2<f32>) -> vec3<f32> {
    var c = sample(base_now, uv).rgb;
    if ((blit.blend & 1u) != 0u) { c = (c + sample(blit.previous, uv).rgb) * 0.5; }
    return c;
}

// Catmull-Rom weights (the cubic that passes through every source pixel and has a little overshoot at edges) for the four source
// pixels at offsets -1, 0, 1, 2 around a position with fraction f. Published in 1974; this is the textbook polynomial.
fn catmull_rom(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    return vec4<f32>(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Bilinear weights over the four source columns (or rows) -1, 0, 1, 2 around the pixel at floor(p), for a position u (in pixels
// from floor(p), between -1 and 2).
fn linear_weights(u: f32) -> vec4<f32> {
    let b = floor(u);
    let t = u - b;
    if (b < 0.0) { return vec4<f32>(1.0 - t, t, 0.0, 0.0); }
    if (b < 1.0) { return vec4<f32>(0.0, 1.0 - t, t, 0.0); }
    return vec4<f32>(0.0, 0.0, 1.0 - t, t);
}

fn row4(a: vec3<f32>, b: vec3<f32>, c: vec3<f32>, d: vec3<f32>, w: vec4<f32>) -> vec3<f32> {
    return a * w.x + b * w.y + c * w.z + d * w.w;
}

// Sharp look: a Catmull-Rom cubic enlargement (text and the health bar keep their edges, unlike a plain blend), then a light
// contrast-adaptive sharpening: the pixel is pushed away from the average of its four neighbours on the screen, less where the
// neighbourhood is already near black or white (so that edges do not get halos). Written from the public description of the idea
// (the amount follows how much room there is to the nearest of 0 and 1), not from any source code.
// The 4x4 source pixels around the position are read once (16 reads; the soft look reads 4) into named variables (an array that is
// indexed while running was slower on the Intel chip), and the cubic and the four neighbour blends are all taken from them.
// With `edges` the edge smoothing follows (edge_aa), and the five source pixels its test reads, which always lie in this 4x4 block,
// are taken from these reads: the same values, without reading them again.
fn sharp_scene(uv: vec2<f32>, edges: bool) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * size - 0.5;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let t00 = scene_texel(x + -1, y + -1);
    let t01 = scene_texel(x + 0, y + -1);
    let t02 = scene_texel(x + 1, y + -1);
    let t03 = scene_texel(x + 2, y + -1);
    let t10 = scene_texel(x + -1, y + 0);
    let t11 = scene_texel(x + 0, y + 0);
    let t12 = scene_texel(x + 1, y + 0);
    let t13 = scene_texel(x + 2, y + 0);
    let t20 = scene_texel(x + -1, y + 1);
    let t21 = scene_texel(x + 0, y + 1);
    let t22 = scene_texel(x + 1, y + 1);
    let t23 = scene_texel(x + 2, y + 1);
    let t30 = scene_texel(x + -1, y + 2);
    let t31 = scene_texel(x + 0, y + 2);
    let t32 = scene_texel(x + 1, y + 2);
    let t33 = scene_texel(x + 2, y + 2);
    // one screen pixel in source pixels (at most one source pixel, so the neighbours stay inside the 4x4 block)
    let d = clamp(size / vec2<f32>(f32(blit.out_width), f32(blit.out_height)), vec2<f32>(0.0), vec2<f32>(0.99));
    let cx = catmull_rom(f.x);
    let cy = catmull_rom(f.y);
    let lx = linear_weights(f.x);
    let ly = linear_weights(f.y);
    let wxm = linear_weights(f.x - d.x);
    let wxp = linear_weights(f.x + d.x);
    let wyn = linear_weights(f.y - d.y);
    let wys = linear_weights(f.y + d.y);
    let c = row4(t00, t01, t02, t03, cx) * cy.x + row4(t10, t11, t12, t13, cx) * cy.y + row4(t20, t21, t22, t23, cx) * cy.z + row4(t30, t31, t32, t33, cx) * cy.w;
    let n = row4(t00, t01, t02, t03, lx) * wyn.x + row4(t10, t11, t12, t13, lx) * wyn.y + row4(t20, t21, t22, t23, lx) * wyn.z + row4(t30, t31, t32, t33, lx) * wyn.w;
    let s = row4(t00, t01, t02, t03, lx) * wys.x + row4(t10, t11, t12, t13, lx) * wys.y + row4(t20, t21, t22, t23, lx) * wys.z + row4(t30, t31, t32, t33, lx) * wys.w;
    let w = row4(t00, t01, t02, t03, wxm) * ly.x + row4(t10, t11, t12, t13, wxm) * ly.y + row4(t20, t21, t22, t23, wxm) * ly.z + row4(t30, t31, t32, t33, wxm) * ly.w;
    let e = row4(t00, t01, t02, t03, wxp) * ly.x + row4(t10, t11, t12, t13, wxp) * ly.y + row4(t20, t21, t22, t23, wxp) * ly.z + row4(t30, t31, t32, t33, wxp) * ly.w;
    let mn = min(min(min(n, s), min(w, e)), c);
    let mx = max(max(max(n, s), max(w, e)), c);
    let amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3<f32>(0.0001)), vec3<f32>(0.0), vec3<f32>(1.0)));
    let k = -amp * SHARPNESS;
    let sharp = (c + (n + s + w + e) * k) / (1.0 + 4.0 * k);
    if (!edges) { return sharp; }
    // edge_aa's source pixel (the one uv falls in) is the block's (1, 1) or (2, 2) or a mix of the two per axis
    let at = vec2<i32>(floor(uv * size));
    let dx = at.x - x;
    let dy = at.y - y;
    if (dx < 0 || dx > 1 || dy < 0 || dy > 1) { return edge_aa(uv, sharp); }
    let xl = dx == 1;
    let yl = dy == 1;
    // the corners of the 3x3 around it and its middle: block columns dx, dx + 1, dx + 2 and rows dy, dy + 1, dy + 2
    let nw = luma(select(select(t00, t01, xl), select(t10, t11, xl), yl));
    let ne = luma(select(select(t02, t03, xl), select(t12, t13, xl), yl));
    let sw = luma(select(select(t20, t21, xl), select(t30, t31, xl), yl));
    let se = luma(select(select(t22, t23, xl), select(t32, t33, xl), yl));
    let m = luma(select(select(t11, t12, xl), select(t21, t22, xl), yl));
    // (edge_tail reads the plain blend scene(uv) again: the same blend from the block's middle four gave a few window pixels one step
    // apart, PS2_BLIT_CHECK, since the compiler rounds the position's arithmetic differently there)
    return edge_tail(uv, sharp, nw, ne, sw, se, m);
}

fn luma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

// The colour of one source pixel (no blending between pixels): the cheap read the edge test uses.
fn scene_texel(x: i32, y: i32) -> vec3<f32> {
    var c = texel(base_now, x, y).rgb;
    if ((blit.blend & 1u) != 0u) { c = (c + texel(blit.previous, x, y).rgb) * 0.5; }
    return c;
}

fn edge_aa(uv: vec2<f32>, center: vec3<f32>) -> vec3<f32> {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    // The edge test reads the five source pixels around this one (one read each, instead of a smooth
    // blend per neighbour): most of the picture is flat and stops here, so this is what the picture costs.
    let c = vec2<i32>(floor(uv * vec2<f32>(f32(blit.width), f32(blit.height))));
    let nw = luma(scene_texel(c.x - 1, c.y - 1));
    let ne = luma(scene_texel(c.x + 1, c.y - 1));
    let sw = luma(scene_texel(c.x - 1, c.y + 1));
    let se = luma(scene_texel(c.x + 1, c.y + 1));
    let m = luma(scene_texel(c.x, c.y));
    return edge_tail(uv, center, nw, ne, sw, se, m);
}

// The rest of edge_aa from the brightness of the five source pixels.
fn edge_tail(uv: vec2<f32>, center: vec3<f32>, nw: f32, ne: f32, sw: f32, se: f32, m: f32) -> vec3<f32> {
    let texel_step = 1.0 / vec2<f32>(f32(blit.width), f32(blit.height));
    let low = min(m, min(min(nw, ne), min(sw, se)));
    let high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    var direction = vec2<f32>(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    let reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    // The dotted noise the first version left along hard edges (health bar ends, text) came from here: an edge that is nearly
    // straight up/down or left/right got a direction of up to 8 source pixels, so the blend reached far along the edge and pulled in
    // unrelated dark and bright pixels as dots and ticks. A straight edge has no stairs to smooth, so it is left alone, and the
    // reach along a slanted one is at most EDGE_REACH source pixels.
    let ax = abs(direction.x);
    let ay = abs(direction.y);
    if (min(ax, ay) < max(max(ax, ay) * EDGE_SLANT, reduce)) { return center; }
    direction = clamp(direction / (min(ax, ay) + reduce), vec2<f32>(-EDGE_REACH), vec2<f32>(EDGE_REACH)) * texel_step;
    // The blends along the edge are taken from the plain smooth blend (4 reads each; the cubic would cost 16 each), and what they change
    // against the plain blend at this pixel is added to `center`. For the soft and crisp looks `center` is that blend itself, so the
    // result is the blend along the edge; for Sharp the cubic and the sharpening stay (text stays crisp) and the stairs are smoothed on top.
    let plain = scene(uv);
    let a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    let b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    let lb = luma(b);
    return center + (select(b, a, lb < low || lb > high) - plain);
}

// A plain smooth blend of the four source pixels around p (in source pixels, from the corner of the first).
fn smooth_at(p: vec2<f32>) -> vec3<f32> {
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(scene_texel(x, y), scene_texel(x + 1, y), f.x);
    let bottom = mix(scene_texel(x, y + 1), scene_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

// A picture bigger than the window (an upscaled one in a smaller window): the looks above enlarge, and reading a few source pixels
// per screen pixel skips the rest, which put jagged steps along thin edges such as text. Here every screen pixel is the average of
// the source area it covers (2 to 6 smooth reads each way), the clean reduction that upscaling is for; it needs no edge smoothing.
fn reduced_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let footprint = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    let n = vec2<i32>(clamp(ceil(footprint) + 1.0, vec2<f32>(2.0), vec2<f32>(6.0)));
    let centre = uv * size - 0.5;
    var sum = vec3<f32>(0.0);
    for (var j = 0; j < n.y; j = j + 1) {
        for (var i = 0; i < n.x; i = i + 1) {
            let offset = ((vec2<f32>(f32(i), f32(j)) + 0.5) / vec2<f32>(n) - 0.5) * footprint;
            sum = sum + smooth_at(centre + offset);
        }
    }
    return sum / f32(n.x * n.y);
}

// The looks when the picture is bigger than the window (reduced_scene): "Soft" is the plain reduction; "Crisp" and "Sharp" sharpen it
// (a little, a lot) against the four reductions one window pixel around, kept within their lowest and highest colours (no halos).
// Before, every look gave the same picture there (4x and up in a 1440p window).
fn reduced_look(uv: vec2<f32>, c: vec3<f32>) -> vec3<f32> {
    if ((blit.options & 2u) != 0u) { return c; }
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let fp = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    let p = uv * size - 0.5;
    let n = smooth_at(p + vec2<f32>(0.0, -fp.y));
    let s = smooth_at(p + vec2<f32>(0.0, fp.y));
    let w = smooth_at(p + vec2<f32>(-fp.x, 0.0));
    let e = smooth_at(p + vec2<f32>(fp.x, 0.0));
    let k = select(0.45, 1.1, (blit.options & 4u) != 0u);
    let sharp = c + k * (c - 0.25 * (n + s + w + e));
    let lo = min(min(min(n, s), min(w, e)), c);
    let hi = max(max(max(n, s), max(w, e)), c);
    return clamp(sharp, lo, hi);
}

// Detail (option bit 25, tests: PS2_DETAIL_TEST=1 and F7, 2026-12-20): the texture detail of a picture bigger than the window is
// lifted against a wider average (two window pixels around) in the brightness only, less where the contrast is already strong, and kept
// within the lowest and highest brightness around (no bright or dark rims). The low-resolution textures look less washed out.
const DETAIL: f32 = 0.7;
fn detail_look(uv: vec2<f32>, c: vec3<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let fp = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height)) * 2.0;
    let p = uv * size - 0.5;
    let n = luma(smooth_at(p + vec2<f32>(0.0, -fp.y)));
    let s = luma(smooth_at(p + vec2<f32>(0.0, fp.y)));
    let w = luma(smooth_at(p + vec2<f32>(-fp.x, 0.0)));
    let e = luma(smooth_at(p + vec2<f32>(fp.x, 0.0)));
    let y = luma(c);
    let lo = min(min(min(n, s), min(w, e)), y);
    let hi = max(max(max(n, s), max(w, e)), y);
    let k = DETAIL * clamp(1.0 - (hi - lo) * 1.5, 0.25, 1.0);
    let d = clamp(y + k * (y - 0.25 * (n + s + w + e)), lo - 0.02, hi + 0.02) - y;
    return c + vec3<f32>(d);
}

fn reduced() -> bool {
    return blit.width > blit.out_width + blit.out_width / 16u || blit.height > blit.out_height + blit.out_height / 16u;
}

// One window pixel of the picture base_now with the look and the edge smoothing.
fn look_at(uv: vec2<f32>) -> vec3<f32> {
    var c: vec3<f32>;
    if (reduced()) {
        c = reduced_look(uv, reduced_scene(uv));
        if ((blit.options & 0x2000000u) != 0u) { c = detail_look(uv, c); }
        // the edge smoothing (option bit 0) now also when the picture is bigger than the window: the reduction averages what each window
        // pixel covers, but the stairs of the picture itself stayed
        if ((blit.options & 1u) != 0u) { c = edge_aa(uv, c); }
    } else if ((blit.options & 4u) != 0u) {
        c = sharp_scene(uv, (blit.options & 1u) != 0u);
    } else {
        c = scene(uv);
        if ((blit.options & 1u) != 0u) { c = edge_aa(uv, c); }
    }
    return c;
}

// Temporal anti-aliasing (option bit 3), without motion vectors (a PS2 picture has none): the previous picture at the same place is
// kept within the lowest and highest colours of the 3 x 3 picture pixels around this one in this picture, and mixed in. An edge that
// flickers between two places from picture to picture (the crawling stairs when the camera or the scene moves slowly, the boat's
// rocking) shows the mean of the two; something that moved is mostly outside those colours, so it leaves no trail.
fn temporal(uv: vec2<f32>, c: vec3<f32>) -> vec3<f32> {
    base_now = blit.previous;
    let p = look_at(uv);
    base_now = blit.current;
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let step = vec2<i32>(max(round(size / vec2<f32>(f32(blit.out_width), f32(blit.out_height))), vec2<f32>(1.0)));
    let at = vec2<i32>(floor(uv * size));
    var lo = c;
    var hi = c;
    for (var j = -1; j <= 1; j = j + 1) {
        for (var i = -1; i <= 1; i = i + 1) {
            let t = scene_texel(at.x + i * step.x, at.y + j * step.y);
            lo = min(lo, t);
            hi = max(hi, t);
        }
    }
    return mix(c, clamp(p, lo, hi), TEMPORAL_MIX);
}

// HDR (keys.ini hdr): how many times brighter than white the brightest part of the picture may be; 1: no HDR, and the picture is as it was. The light above 255 that the
// renderer kept (gs.wgsl OVER) lies a quarter of `pixels` after the picture (the renderer's scratch buffer, whose size goes with the resolution).
override HDR_PEAK: f32 = 1.0;
fn over_texel(x: i32, y: i32) -> vec3<f32> {
    let picture = select(base_now, blit.blend >> 4u, (blit.options & 16u) != 0u);   // (with SMAA base_now is a place in smaa_view)
    let v = pixels[picture + arrayLength(&pixels) / 4u + u32(clamp(y, 0, i32(blit.height) - 1)) * blit.width + u32(clamp(x, 0, i32(blit.width) - 1))];
    return vec3<f32>(f32(v & 1023u), f32((v >> 10u) & 1023u), f32((v >> 20u) & 1023u)) / 255.0;
}
fn over_scene(uv: vec2<f32>) -> vec3<f32> {
    let p = uv * vec2<f32>(f32(blit.width), f32(blit.height)) - 0.5;
    let i = vec2<i32>(floor(p));
    let f = fract(p);
    return mix(mix(over_texel(i.x, i.y), over_texel(i.x + 1, i.y), f.x), mix(over_texel(i.x, i.y + 1), over_texel(i.x + 1, i.y + 1), f.x), f.y);
}

@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    base_now = blit.current;
    // option bit 24 (gpu.cpp kCropFilm): a 4:3 film shown in a 16:9 picture as the HD Remaster shows it, the middle 21/26 of its lines (336 of 416); in a 16:10 one (bit 26) 35/39
    var uv = in.uv;
    if ((blit.options & 0x1000000u) != 0u) {
        if ((blit.options & 0x4000000u) != 0u) { uv.y = 2.0 / 39.0 + uv.y * (35.0 / 39.0); } else { uv.y = 2.5 / 26.0 + uv.y * (21.0 / 26.0); }
    }
    var c = look_at(uv);
    if ((blit.options & 8u) != 0u && (blit.blend & 3u) == 2u) { c = temporal(uv, c); }
    c = clamp(c, vec3<f32>(0.0), vec3<f32>(1.0));
    if (HDR_PEAK > 1.0) {   // each colour as bright as the game drew it, coming up to blit.hdr.x gently. Where nothing was cut off it is as it was (a shape cut off at white and then mixed in half transparent is brighter too, though below white)
        let over = over_scene(uv);
        if (any(over > vec3<f32>(0.0))) {
            let light = pow(c + over, vec3<f32>(2.2));
            let room = max(blit.hdr.x - 1.0, 0.001);
            let high = 1.0 + room * (1.0 - exp(-max(light - 1.0, vec3<f32>(0.0)) / room));
            c = pow(select(light, high, light > vec3<f32>(1.0)), vec3<f32>(1.0 / 2.2));
        }
        if (blit.hdr.y != 1.0) { c = c * pow(blit.hdr.y, 1.0 / 2.2); }   // (paper white: all of it brighter or darker, as light)
    }
    return vec4<f32>(c, 1.0);
}

// ---- SMAA (option bit 4) ---------------------------------------------------------------------------------------------------------------
// Subpixel Morphological Antialiasing, Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez (2013),
// github.com/iryoku/smaa, MIT licence: SMAA 1x with luma edges, 16 search steps and corner detection (the "high" preset without the
// diagonal search), ported from SMAA.hlsl. It works on the picture at its own resolution (the game's picture times the scale), before
// the blit enlarges or reduces it: three compute passes, smaa_edges, smaa_weights and smaa_blend, from the picture in `pixels` (at
// sm.src) into `smaa_rw` (edges at 0, blend weights at sm.field, the result at sm.out); the blit then reads the result from `smaa_view`.
// The lookup tables of SMAA (AreaTex, SearchTex) are in the same buffer after the four pictures (gpu.cpp uploads them).
// The textures of the reference are read here from buffers; the bilinear reads it relies on are done by hand.

struct Smaa {
    width: u32,
    height: u32,
    src: u32,    // the picture, in `pixels`
    out: u32,    // where the result goes, in smaa_rw
    field: u32,  // words of one picture slot: edges at 0, weights at field, results at 2 * field and 3 * field, then the tables
    pad0: u32,
    pad1: u32,
    pad2: u32,
}

@group(0) @binding(2) var<storage, read> smaa_view: array<u32>;
@group(0) @binding(3) var<storage, read_write> smaa_rw: array<u32>;
@group(0) @binding(4) var<uniform> sm: Smaa;

const SMAA_THRESHOLD: f32 = 0.1;
const SMAA_MAX_SEARCH_STEPS: f32 = 16.0;
const SMAA_CORNER_ROUNDING_NORM: f32 = 0.25;
const SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR: f32 = 2.0;
const SMAA_AREATEX_MAX_DISTANCE: f32 = 16.0;
const SMAA_AREATEX_PIXEL_SIZE: vec2<f32> = vec2<f32>(1.0 / 160.0, 1.0 / 560.0);
const SMAA_AREATEX_SUBTEX_SIZE: f32 = 1.0 / 7.0;
const SMAA_SEARCHTEX_SIZE: vec2<f32> = vec2<f32>(66.0, 33.0);
const SMAA_SEARCHTEX_PACKED_SIZE: vec2<f32> = vec2<f32>(64.0, 16.0);

fn smaa_rt() -> vec4<f32> {
    let w = f32(sm.width);
    let h = f32(sm.height);
    return vec4<f32>(1.0 / w, 1.0 / h, w, h);
}

fn smaa_clamp(x: i32, y: i32) -> u32 {
    let cx = u32(clamp(x, 0, i32(sm.width) - 1));
    let cy = u32(clamp(y, 0, i32(sm.height) - 1));
    return cy * sm.width + cx;
}

// the picture: one pixel (SMAASamplePoint) and a bilinear read (SMAASampleLevelZero with the linear sampler)
fn smaa_color_texel(x: i32, y: i32) -> vec4<f32> { return unpack4x8unorm(pixels[sm.src + smaa_clamp(x, y)]); }
fn smaa_color_point(uv: vec2<f32>) -> vec4<f32> {
    let p = vec2<i32>(floor(uv * smaa_rt().zw));
    return smaa_color_texel(p.x, p.y);
}
fn smaa_color_linear(uv: vec2<f32>) -> vec4<f32> {
    let p = uv * smaa_rt().zw - 0.5;
    let o = floor(p);
    let f = p - o;
    let x = i32(o.x);
    let y = i32(o.y);
    let top = mix(smaa_color_texel(x, y), smaa_color_texel(x + 1, y), f.x);
    let bottom = mix(smaa_color_texel(x, y + 1), smaa_color_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

// the edges (red: an edge at the left of the pixel, green: at its top), stored as unorm bytes
fn smaa_edge_texel(x: i32, y: i32) -> vec2<f32> { return unpack4x8unorm(smaa_rw[smaa_clamp(x, y)]).xy; }
fn smaa_edges_linear(uv: vec2<f32>) -> vec2<f32> {
    let p = uv * smaa_rt().zw - 0.5;
    let o = floor(p);
    let f = p - o;
    let x = i32(o.x);
    let y = i32(o.y);
    let top = mix(smaa_edge_texel(x, y), smaa_edge_texel(x + 1, y), f.x);
    let bottom = mix(smaa_edge_texel(x, y + 1), smaa_edge_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}
fn smaa_edges_offset(uv: vec2<f32>, offset: vec2<f32>) -> vec2<f32> { return smaa_edges_linear(uv + offset * smaa_rt().xy); }

// the blend weights, one pixel
fn smaa_weight_texel(x: i32, y: i32) -> vec4<f32> { return unpack4x8unorm(smaa_rw[sm.field + smaa_clamp(x, y)]); }
fn smaa_weight_point(uv: vec2<f32>) -> vec4<f32> {
    let p = vec2<i32>(floor(uv * smaa_rt().zw));
    return smaa_weight_texel(p.x, p.y);
}

// AreaTex (160 x 560, two channels): bilinear; SearchTex (64 x 16, one channel): its reads fall on texel centres
fn smaa_area_texel(x: i32, y: i32) -> vec2<f32> {
    let cx = u32(clamp(x, 0, 159));
    let cy = u32(clamp(y, 0, 559));
    return unpack4x8unorm(smaa_rw[4u * sm.field + cy * 160u + cx]).xy;
}
fn smaa_area_linear(uv: vec2<f32>) -> vec2<f32> {
    let p = uv * vec2<f32>(160.0, 560.0) - 0.5;
    let o = floor(p);
    let f = p - o;
    let x = i32(o.x);
    let y = i32(o.y);
    let top = mix(smaa_area_texel(x, y), smaa_area_texel(x + 1, y), f.x);
    let bottom = mix(smaa_area_texel(x, y + 1), smaa_area_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}
fn smaa_search_point(uv: vec2<f32>) -> f32 {
    let p = vec2<i32>(floor(uv * SMAA_SEARCHTEX_PACKED_SIZE));
    let cx = u32(clamp(p.x, 0, 63));
    let cy = u32(clamp(p.y, 0, 15));
    return unpack4x8unorm(smaa_rw[4u * sm.field + 160u * 560u + cy * 64u + cx]).x;
}

@compute @workgroup_size(8, 8)
fn smaa_edges(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= sm.width || id.y >= sm.height) { return; }
    let rt = smaa_rt();
    let texcoord = (vec2<f32>(id.xy) + 0.5) * rt.xy;
    let o0 = rt.xyxy * vec4<f32>(-1.0, 0.0, 0.0, -1.0) + texcoord.xyxy;
    let o1 = rt.xyxy * vec4<f32>(1.0, 0.0, 0.0, 1.0) + texcoord.xyxy;
    let o2 = rt.xyxy * vec4<f32>(-2.0, 0.0, 0.0, -2.0) + texcoord.xyxy;
    let weights = vec3<f32>(0.2126, 0.7152, 0.0722);
    let L = dot(smaa_color_point(texcoord).rgb, weights);
    let Lleft = dot(smaa_color_point(o0.xy).rgb, weights);
    let Ltop = dot(smaa_color_point(o0.zw).rgb, weights);
    var delta = vec4<f32>(abs(L - vec2<f32>(Lleft, Ltop)), 0.0, 0.0);
    var edges = step(vec2<f32>(SMAA_THRESHOLD), delta.xy);
    let at = id.y * sm.width + id.x;
    if (dot(edges, vec2<f32>(1.0)) == 0.0) {
        smaa_rw[at] = 0u;
        return;
    }
    let Lright = dot(smaa_color_point(o1.xy).rgb, weights);
    let Lbottom = dot(smaa_color_point(o1.zw).rgb, weights);
    delta = vec4<f32>(delta.xy, abs(L - vec2<f32>(Lright, Lbottom)));
    var maxDelta = max(delta.xy, delta.zw);
    let Lleftleft = dot(smaa_color_point(o2.xy).rgb, weights);
    let Ltoptop = dot(smaa_color_point(o2.zw).rgb, weights);
    delta = vec4<f32>(delta.xy, abs(vec2<f32>(Lleft, Ltop) - vec2<f32>(Lleftleft, Ltoptop)));
    maxDelta = max(maxDelta.xy, delta.zw);
    let finalDelta = max(maxDelta.x, maxDelta.y);
    edges = edges * step(vec2<f32>(finalDelta), SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
    smaa_rw[at] = pack4x8unorm(vec4<f32>(edges, 0.0, 0.0));
}

fn smaa_search_length(e: vec2<f32>, offset: f32) -> f32 {
    var scale = SMAA_SEARCHTEX_SIZE * vec2<f32>(0.5, -1.0);
    var bias = SMAA_SEARCHTEX_SIZE * vec2<f32>(offset, 1.0);
    scale = scale + vec2<f32>(-1.0, 1.0);
    bias = bias + vec2<f32>(0.5, -0.5);
    scale = scale / SMAA_SEARCHTEX_PACKED_SIZE;
    bias = bias / SMAA_SEARCHTEX_PACKED_SIZE;
    return smaa_search_point(scale * e + bias);
}

fn smaa_search_x_left(start: vec2<f32>, end: f32) -> f32 {
    let rt = smaa_rt();
    var texcoord = start;
    var e = vec2<f32>(0.0, 1.0);
    while (texcoord.x > end && e.g > 0.8281 && e.r == 0.0) {
        e = smaa_edges_linear(texcoord);
        texcoord = -vec2<f32>(2.0, 0.0) * rt.xy + texcoord;
    }
    let offset = -(255.0 / 127.0) * smaa_search_length(e, 0.0) + 3.25;
    return rt.x * offset + texcoord.x;
}

fn smaa_search_x_right(start: vec2<f32>, end: f32) -> f32 {
    let rt = smaa_rt();
    var texcoord = start;
    var e = vec2<f32>(0.0, 1.0);
    while (texcoord.x < end && e.g > 0.8281 && e.r == 0.0) {
        e = smaa_edges_linear(texcoord);
        texcoord = vec2<f32>(2.0, 0.0) * rt.xy + texcoord;
    }
    let offset = -(255.0 / 127.0) * smaa_search_length(e, 0.5) + 3.25;
    return -rt.x * offset + texcoord.x;
}

fn smaa_search_y_up(start: vec2<f32>, end: f32) -> f32 {
    let rt = smaa_rt();
    var texcoord = start;
    var e = vec2<f32>(1.0, 0.0);
    while (texcoord.y > end && e.r > 0.8281 && e.g == 0.0) {
        e = smaa_edges_linear(texcoord);
        texcoord = -vec2<f32>(0.0, 2.0) * rt.xy + texcoord;
    }
    let offset = -(255.0 / 127.0) * smaa_search_length(e.gr, 0.0) + 3.25;
    return rt.y * offset + texcoord.y;
}

fn smaa_search_y_down(start: vec2<f32>, end: f32) -> f32 {
    let rt = smaa_rt();
    var texcoord = start;
    var e = vec2<f32>(1.0, 0.0);
    while (texcoord.y < end && e.r > 0.8281 && e.g == 0.0) {
        e = smaa_edges_linear(texcoord);
        texcoord = vec2<f32>(0.0, 2.0) * rt.xy + texcoord;
    }
    let offset = -(255.0 / 127.0) * smaa_search_length(e.gr, 0.5) + 3.25;
    return -rt.y * offset + texcoord.y;
}

fn smaa_area(dist: vec2<f32>, e1: f32, e2: f32, offset: f32) -> vec2<f32> {
    var texcoord = vec2<f32>(SMAA_AREATEX_MAX_DISTANCE) * round(4.0 * vec2<f32>(e1, e2)) + dist;
    texcoord = SMAA_AREATEX_PIXEL_SIZE * texcoord + 0.5 * SMAA_AREATEX_PIXEL_SIZE;
    texcoord.y = SMAA_AREATEX_SUBTEX_SIZE * offset + texcoord.y;
    return smaa_area_linear(texcoord);
}

fn smaa_corner_h(weights: vec2<f32>, texcoord: vec4<f32>, d: vec2<f32>) -> vec2<f32> {
    let leftRight = step(d.xy, d.yx);
    var rounding = (1.0 - SMAA_CORNER_ROUNDING_NORM) * leftRight;
    rounding = rounding / (leftRight.x + leftRight.y);
    var factor = vec2<f32>(1.0);
    factor.x = factor.x - rounding.x * smaa_edges_offset(texcoord.xy, vec2<f32>(0.0, 1.0)).r;
    factor.x = factor.x - rounding.y * smaa_edges_offset(texcoord.zw, vec2<f32>(1.0, 1.0)).r;
    factor.y = factor.y - rounding.x * smaa_edges_offset(texcoord.xy, vec2<f32>(0.0, -2.0)).r;
    factor.y = factor.y - rounding.y * smaa_edges_offset(texcoord.zw, vec2<f32>(1.0, -2.0)).r;
    return weights * clamp(factor, vec2<f32>(0.0), vec2<f32>(1.0));
}

fn smaa_corner_v(weights: vec2<f32>, texcoord: vec4<f32>, d: vec2<f32>) -> vec2<f32> {
    let leftRight = step(d.xy, d.yx);
    var rounding = (1.0 - SMAA_CORNER_ROUNDING_NORM) * leftRight;
    rounding = rounding / (leftRight.x + leftRight.y);
    var factor = vec2<f32>(1.0);
    factor.x = factor.x - rounding.x * smaa_edges_offset(texcoord.xy, vec2<f32>(1.0, 0.0)).g;
    factor.x = factor.x - rounding.y * smaa_edges_offset(texcoord.zw, vec2<f32>(1.0, 1.0)).g;
    factor.y = factor.y - rounding.x * smaa_edges_offset(texcoord.xy, vec2<f32>(-2.0, 0.0)).g;
    factor.y = factor.y - rounding.y * smaa_edges_offset(texcoord.zw, vec2<f32>(-2.0, 1.0)).g;
    return weights * clamp(factor, vec2<f32>(0.0), vec2<f32>(1.0));
}

@compute @workgroup_size(8, 8)
fn smaa_weights(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= sm.width || id.y >= sm.height) { return; }
    let rt = smaa_rt();
    let texcoord = (vec2<f32>(id.xy) + 0.5) * rt.xy;
    let pixcoord = texcoord * rt.zw;
    let o0 = rt.xyxy * vec4<f32>(-0.25, -0.125, 1.25, -0.125) + texcoord.xyxy;
    let o1 = rt.xyxy * vec4<f32>(-0.125, -0.25, -0.125, 1.25) + texcoord.xyxy;
    let o2 = rt.xxyy * (vec4<f32>(-2.0, 2.0, -2.0, 2.0) * SMAA_MAX_SEARCH_STEPS) + vec4<f32>(o0.xz, o1.yw);
    var weights = vec4<f32>(0.0);
    let e = smaa_edge_texel(i32(id.x), i32(id.y));
    if (e.g > 0.0) {  // an edge at the top
        var coords = vec3<f32>(smaa_search_x_left(o0.xy, o2.x), o1.y, 0.0);
        var d = vec2<f32>(coords.x, 0.0);
        let e1 = smaa_edges_linear(coords.xy).r;
        coords.z = smaa_search_x_right(o0.zw, o2.y);
        d.y = coords.z;
        d = abs(round(rt.zz * d - pixcoord.xx));
        let sqrt_d = sqrt(d);
        let e2 = smaa_edges_offset(coords.zy, vec2<f32>(1.0, 0.0)).r;
        var w = smaa_area(sqrt_d, e1, e2, 0.0);
        coords.y = texcoord.y;
        w = smaa_corner_h(w, coords.xyzy, d);
        weights = vec4<f32>(w, weights.zw);
    }
    if (e.r > 0.0) {  // an edge at the left
        var coords = vec3<f32>(o0.x, smaa_search_y_up(o1.xy, o2.z), 0.0);
        var d = vec2<f32>(coords.y, 0.0);
        let e1 = smaa_edges_linear(coords.xy).g;
        coords.z = smaa_search_y_down(o1.zw, o2.w);
        d.y = coords.z;
        d = abs(round(rt.ww * d - pixcoord.yy));
        let sqrt_d = sqrt(d);
        let e2 = smaa_edges_offset(coords.xz, vec2<f32>(0.0, 1.0)).g;
        var w = smaa_area(sqrt_d, e1, e2, 0.0);
        coords.x = texcoord.x;
        w = smaa_corner_v(w, coords.xyxz, d);
        weights = vec4<f32>(weights.xy, w);
    }
    smaa_rw[sm.field + id.y * sm.width + id.x] = pack4x8unorm(weights);
}

@compute @workgroup_size(8, 8)
fn smaa_blend(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x >= sm.width || id.y >= sm.height) { return; }
    let rt = smaa_rt();
    let texcoord = (vec2<f32>(id.xy) + 0.5) * rt.xy;
    let offset = rt.xyxy * vec4<f32>(1.0, 0.0, 0.0, 1.0) + texcoord.xyxy;
    var a: vec4<f32>;
    a.x = smaa_weight_point(offset.xy).a;  // right
    a.y = smaa_weight_point(offset.zw).g;  // bottom
    let here = smaa_weight_point(texcoord);
    a.w = here.x;
    a.z = here.z;
    var color: vec4<f32>;
    if (dot(a, vec4<f32>(1.0)) < 1e-5) {
        color = smaa_color_texel(i32(id.x), i32(id.y));
    } else {
        let h = max(a.x, a.z) > max(a.y, a.w);
        var blendingOffset = vec4<f32>(0.0, a.y, 0.0, a.w);
        var blendingWeight = a.yw;
        if (h) {
            blendingOffset = vec4<f32>(a.x, 0.0, a.z, 0.0);
            blendingWeight = a.xz;
        }
        blendingWeight = blendingWeight / dot(blendingWeight, vec2<f32>(1.0));
        let blendingCoord = blendingOffset * vec4<f32>(rt.xy, -rt.xy) + texcoord.xyxy;
        color = blendingWeight.x * smaa_color_linear(blendingCoord.xy) + blendingWeight.y * smaa_color_linear(blendingCoord.zw);
    }
    smaa_rw[sm.out + id.y * sm.width + id.x] = pack4x8unorm(color);
}
