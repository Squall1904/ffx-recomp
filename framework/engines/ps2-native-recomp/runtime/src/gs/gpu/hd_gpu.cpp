// The network of hd_made.cpp on the graphics chip. On the processor a painted background of 512 x 448 takes about a second of eight threads, and a room
// seen for the first time showed the game's own picture until then. A graphics card does the same sums in milliseconds.
//
// The numbers of a layer lie in one buffer as 16 planes, each with 4 of the 64 channels of every pixel, with one spare pixel of zeros all round (what the
// network sees outside a picture). A layer makes, for every pixel, 16 groups of 4 channels out of the 16 groups of its 3 x 3 pixels: 2304 matrices of
// 4 x 4. One invocation makes four groups for a square of 2 x 2 pixels. Tried on an RTX 4090 (a picture of 528 x 464, all 34 layers; go_net2.sh, go_net3.sh):
// pixel after pixel instead of planes 24 ms, planes 16 ms (what a workgroup reads for one group of channels lies together); one group for 4 x 4 pixels
// 59 ms, for 4 x 2 79 ms, eight groups for 2 x 2 the same 16 ms but slow to compile; 32-bit numbers 24 ms instead of 16. On the AMD chip inside a Ryzen
// the same form is the best one too (0.8 s, no faster than its processor).
#include "hd_gpu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace hdgpu {
namespace {

constexpr std::uint32_t kSide = 2;           // one invocation makes kSide x kSide pixels ...
constexpr std::uint32_t kMany = 4;           // ... of so many groups of four channels
constexpr std::uint32_t kGroup = 16;         // kGroup x kGroup invocations a workgroup
constexpr std::uint32_t kSlot = 256;         // a dynamic uniform's step
constexpr std::uint32_t kSlots = 1024;

WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::string layer_text(bool half) {
    const std::string F = half ? "f16" : "f32", zero = "vec4<" + F + ">()";
    const auto n = [](std::uint32_t v) { return std::to_string(v); };
    const auto sum = [&](std::uint32_t g, std::uint32_t q) { return "s" + n(g) + "_" + n(q); };
    std::string t = half ? "enable f16;\n" : "";
    t += "struct P { w: u32, h: u32, cin: u32, cout: u32, wat: u32, bat: u32, last: u32, z0: u32 }\n"
         "@group(0) @binding(0) var<storage, read> a: array<vec4<" + F + ">>;\n"
         "@group(0) @binding(1) var<storage, read_write> b: array<vec4<" + F + ">>;\n"
         "@group(0) @binding(2) var<storage, read> wt: array<mat4x4<" + F + ">>;\n"
         "@group(0) @binding(3) var<storage, read> bs: array<vec4<" + F + ">>;\n"
         "@group(0) @binding(4) var<uniform> p: P;\n"
         "@compute @workgroup_size(" + n(kGroup) + ", " + n(kGroup) + ", 1)\n"
         "fn layer(@builtin(global_invocation_id) g: vec3<u32>) {\n"
         "let o = (g.z + p.z0) * " + n(kMany) + "u; let x = g.x * " + n(kSide) + "u; let y = g.y * " + n(kSide) + "u;\n"
         "if (x >= p.w || y >= p.h) { return; }\n"
         "let sw = p.w + 2u; let plane = sw * (p.h + 2u); let base = y * sw + x;\n";
    for (std::uint32_t g = 0; g < kMany; ++g)
        for (std::uint32_t q = 0; q < kSide * kSide; ++q) t += "var " + sum(g, q) + " = bs[p.bat + (o + " + n(g) + "u) * 2u];\n";
    t += "for (var k = 0u; k < p.cin; k = k + 1u) {\n";
    for (std::uint32_t r = 0; r < kSide + 2; ++r) {
        t += "let r" + n(r) + " = k * plane + base + " + n(r) + "u * sw;\n";
        for (std::uint32_t c = 0; c < kSide + 2; ++c) t += "let f" + n(r) + "_" + n(c) + " = a[r" + n(r) + " + " + n(c) + "u];\n";
    }
    for (std::uint32_t g = 0; g < kMany; ++g) {
        t += "let w" + n(g) + " = p.wat + ((o + " + n(g) + "u) * p.cin + k) * 9u;\n";
        for (std::uint32_t k = 0; k < 9; ++k) {
            t += "{ let m = wt[w" + n(g) + " + " + n(k) + "u];\n";
            for (std::uint32_t q = 0; q < kSide * kSide; ++q)
                t += sum(g, q) + " = " + sum(g, q) + " + m * f" + n(q / kSide + k / 3) + "_" + n(q % kSide + k % 3) + ";\n";
            t += "}\n";
        }
    }
    t += "}\nlet d = (y + 1u) * sw + x + 1u;\n";
    for (std::uint32_t g = 0; g < kMany; ++g) {
        t += "{ let sl = bs[p.bat + (o + " + n(g) + "u) * 2u + 1u];\n";
        for (std::uint32_t q = 0; q < kSide * kSide; ++q)
            t += "if (p.last == 0u) { " + sum(g, q) + " = max(" + sum(g, q) + ", " + zero + ") + sl * min(" + sum(g, q) + ", " + zero + "); }\n"
                 "b[(o + " + n(g) + "u) * plane + d + " + n(q / kSide) + "u * sw + " + n(q % kSide) + "u] = " + sum(g, q) + ";\n";
        t += "}\n";
    }
    return t + "}\n";
}

std::string into_text(bool half) {
    const std::string F = half ? "f16" : "f32";
    return (half ? "enable f16;\n" : "") + std::string(
        "struct E { w: u32, h: u32, at: u32, pad: u32 }\n"
        "@group(0) @binding(0) var<storage, read> src: array<u32>;\n"
        "@group(0) @binding(1) var<storage, read_write> pic: array<vec4<") + F + ">>;\n"
        "@group(0) @binding(4) var<uniform> e: E;\n"
        "@compute @workgroup_size(8, 8)\n"
        "fn into(@builtin(global_invocation_id) g: vec3<u32>) {\n"
        "    let sw = e.w + 2u;\n"
        "    if (g.x >= sw || g.y >= e.h + 2u) { return; }\n"
        "    var v = vec3<f32>();\n"
        "    if (g.x > 0u && g.y > 0u && g.x <= e.w && g.y <= e.h) { v = unpack4x8unorm(src[e.at + (g.y - 1u) * e.w + g.x - 1u]).xyz; }\n"
        "    pic[g.y * sw + g.x] = vec4<" + F + ">(vec4<f32>(v, 0.0));\n"
        "}\n";
}

// The network clears away what is faint (the folds of a sleeve, the stains of a wall) and shifts the colours a little. What each texel has lost on average, at most 16 of 255, is worked out
// here from its sixteen pixels, and outof gives it back, smoothed over the texels around: the lines stay the network's, the colours and the stains are the game's.
std::string mean_text(bool half) {
    const std::string F = half ? "f16" : "f32";
    return (half ? "enable f16;\n" : "") + std::string(
        "struct O { w: u32, h: u32, left: u32, top: u32, width: u32, height: u32, step: u32, alpha: u32, at: u32, pitch: u32, mode: u32, hi: u32 }\n"
        "@group(0) @binding(0) var<storage, read> pic: array<vec4<") + F + ">>;\n"
        "@group(0) @binding(1) var<storage, read_write> off: array<vec4<" + F + ">>;\n"
        "@group(0) @binding(2) var<storage, read> x48: array<vec4<" + F + ">>;\n"
        "@group(0) @binding(4) var<uniform> p: O;\n"
        "@compute @workgroup_size(8, 8)\n"
        "fn mean(@builtin(global_invocation_id) g: vec3<u32>) {\n"
        "    if (g.x >= p.w || g.y >= p.h) { return; }\n"
        "    let i = (g.y + 1u) * (p.w + 2u) + g.x + 1u;\n"
        "    let plane = (p.w + 2u) * (p.h + 2u);\n"
        "    let own = vec3<f32>(pic[i].xyz);\n"
        "    var sum = vec3<f32>();\n"
        "    for (var q = 0u; q < 4u; q = q + 1u) {\n"
        "        let k = q * plane + i;\n"
        "        sum.x = sum.x + dot(clamp(vec4<f32>(x48[k]) + own.x, vec4<f32>(0.0), vec4<f32>(1.0)), vec4<f32>(1.0));\n"
        "        sum.y = sum.y + dot(clamp(vec4<f32>(x48[k + 4u * plane]) + own.y, vec4<f32>(0.0), vec4<f32>(1.0)), vec4<f32>(1.0));\n"
        "        sum.z = sum.z + dot(clamp(vec4<f32>(x48[k + 8u * plane]) + own.z, vec4<f32>(0.0), vec4<f32>(1.0)), vec4<f32>(1.0));\n"
        "    }\n"
        "    off[i] = vec4<" + F + ">(vec4<f32>(clamp(own - sum / 16.0, vec3<f32>(-16.0 / 255.0), vec3<f32>(16.0 / 255.0)), 0.0));\n"
        "}\n";
}

std::string outof_text(bool half) {
    const std::string F = half ? "f16" : "f32";
    return (half ? "enable f16;\n" : "") + std::string(
        "struct O { w: u32, h: u32, left: u32, top: u32, width: u32, height: u32, step: u32, alpha: u32, at: u32, pitch: u32, mode: u32, hi: u32 }\n"
        "@group(0) @binding(0) var<storage, read> pic: array<vec4<") + F + ">>;\n"
        "@group(0) @binding(1) var<storage, read_write> dst: array<u32>;\n"
        "@group(0) @binding(2) var<storage, read> x48: array<vec4<" + F + ">>;\n"
        "@group(0) @binding(3) var<storage, read> off: array<vec4<" + F + ">>;\n"
        "@group(0) @binding(4) var<uniform> p: O;\n"
        // one pixel of the picture made four times as large, 0 to 255, as the processor's version rounds it
        "fn big(x: u32, y: u32) -> vec3<u32> {\n"
        "    let i = (y / 4u + 1u) * (p.w + 2u) + x / 4u + 1u;\n"
        "    let plane = (p.w + 2u) * (p.h + 2u);\n"
        "    let q = (y % 4u) * plane + i;\n"
        "    let c = x % 4u;\n"
        "    let v = vec3<f32>(f32(x48[q][c]), f32(x48[q + 4u * plane][c]), f32(x48[q + 8u * plane][c])) + vec3<f32>(pic[i].xyz);\n"
        "    return vec3<u32>(clamp(v * 255.0 + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));\n"
        "}\n"
        "@compute @workgroup_size(8, 8)\n"
        "fn outof(@builtin(global_invocation_id) g: vec3<u32>) {\n"
        "    if (g.x >= p.width || g.y >= p.height) { return; }\n"
        "    var sum = vec3<u32>();\n"
        "    var grey = 0u;\n"
        "    for (var y = 0u; y < p.step; y = y + 1u) {\n"
        "        for (var x = 0u; x < p.step; x = x + 1u) {\n"
        "            let c = big(p.left + g.x * p.step + x, p.top + g.y * p.step + y);\n"
        "            sum = sum + c;\n"
        "            grey = grey + (c.x + c.y + c.z) / 3u;\n"
        "        }\n"
        "    }\n"
        "    let d = p.step * p.step;\n"
        "    let at = p.at + g.y * p.pitch + g.x;\n"
        "    if (p.mode == 0u) {\n"
        "        let t = (vec2<f32>(f32(p.left), f32(p.top)) + (vec2<f32>(g.xy) + 0.5) * f32(p.step)) / 4.0 - 0.5;\n"   // (mean's: halfway between the texels as the picture is, each with its neighbours by 1 2 1)
        "        let f = fract(t);\n"
        "        let o = vec2<i32>(floor(t));\n"
        "        var wx = vec4<f32>(1.0 - f.x, 2.0 - f.x, 1.0 + f.x, f.x) / 4.0;\n"
        "        var wy = vec4<f32>(1.0 - f.y, 2.0 - f.y, 1.0 + f.y, f.y) / 4.0;\n"
        "        var back = vec3<f32>();\n"
        "        for (var y = 0; y < 4; y = y + 1) {\n"
        "            for (var x = 0; x < 4; x = x + 1) {\n"
        "                let q = vec2<u32>(clamp(o + vec2<i32>(x, y), vec2<i32>(0), vec2<i32>(i32(p.w) + 1, i32(p.h) + 1)));\n"
        "                back = back + vec3<f32>(off[q.y * (p.w + 2u) + q.x].xyz) * (wx[x] * wy[y]);\n"
        "            }\n"
        "        }\n"
        "        sum = vec3<u32>(clamp(vec3<f32>(sum) / f32(d) + back * 255.0 + 0.5, vec3<f32>(0.0), vec3<f32>(255.0)));\n"
        "        dst[at] = sum.x | (sum.y << 8u) | (sum.z << 16u) | (p.alpha << 24u);\n"
        "        return;\n"
        "    }\n"
        "    let a = (grey + d / 2u) / d;\n"
        "    if (p.mode == 2u) { dst[at] = (dst[at] & 0xFFFFFFu) | (select(min(max(p.hi, 128u), (a + 1u) / 2u), 0u, a < 4u) << 24u); return; }\n"   // (a soft one: all of it)
        "    var top = 0u;\n"
        "    if (a >= 253u) { top = min(p.hi, 128u); } else if (a >= 20u) { top = min(max(p.hi, 128u), (a + 1u) / 2u); }\n"   // (as in make_picture)
        "    dst[at] = (dst[at] & 0xFFFFFFu) | (top << 24u);\n"
        "}\n";
}

// the game's own texels, each made 2^shift x 2^shift
const char *fill_text() {
    return "struct F { w: u32, h: u32, at: u32, shift: u32, to: u32, pad0: u32, pad1: u32, pad2: u32 }\n"
           "@group(0) @binding(0) var<storage, read> src: array<u32>;\n"
           "@group(0) @binding(1) var<storage, read_write> dst: array<u32>;\n"
           "@group(0) @binding(4) var<uniform> p: F;\n"
           "@compute @workgroup_size(16, 16)\n"
           "fn fill(@builtin(global_invocation_id) g: vec3<u32>) {\n"
           "    let w = p.w << p.shift;\n"
           "    if (g.x >= w || g.y >= (p.h << p.shift)) { return; }\n"
           "    dst[p.to + g.y * w + g.x] = src[p.at + (g.y >> p.shift) * p.w + (g.x >> p.shift)];\n"
           "}\n";
}

std::uint16_t to_half(float f) {
    std::uint32_t b;
    std::memcpy(&b, &f, 4);
    const std::uint32_t sign = (b >> 16) & 0x8000u;
    const std::int32_t e = static_cast<std::int32_t>((b >> 23) & 255u) - 112;
    std::uint32_t m = b & 0x7FFFFFu;
    if (e >= 31) return static_cast<std::uint16_t>(sign | 0x7BFFu);
    if (e <= 0) {
        if (e < -10) return static_cast<std::uint16_t>(sign);
        m |= 0x800000u;
        const std::uint32_t shift = static_cast<std::uint32_t>(14 - e);
        return static_cast<std::uint16_t>(sign | ((m + (1u << (shift - 1))) >> shift));
    }
    return static_cast<std::uint16_t>((sign | (static_cast<std::uint32_t>(e) << 10) | (m >> 13)) + ((m >> 12) & 1u));
}

}

WGPUBuffer Net::buffer(std::uint64_t bytes, WGPUBufferUsage usage) const {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = (bytes + 15) & ~15ull;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(device_, &d);
}

bool Net::init(WGPUDevice device, WGPUQueue queue, const hdmade::Net &net, bool half) {
    release();
    if (!device || !queue || net.feat % 4 || net.layers < 3 || net.layers * 4 > kSlots || net.feat / 4 % kMany || 12 % kMany) return false;
    device_ = device, queue_ = queue, half_ = half, layers_ = net.layers, groups_ = net.feat / 4;
    // the weights: per layer, per group made, per group read, per place of the 3 x 3: a matrix whose columns are the four channels read
    std::vector<float> w, b;
    info_.clear();
    for (std::uint32_t l = 0; l < layers_; ++l) {
        const std::uint32_t cout = l + 1 == layers_ ? 48u : net.feat, cin = l ? net.feat : 3u, go = cout / 4, gi = (cin + 3) / 4;
        info_.push_back({gi, go, static_cast<std::uint32_t>(w.size() / 16), static_cast<std::uint32_t>(b.size() / 4)});
        for (std::uint32_t o = 0; o < go; ++o)
            for (std::uint32_t i = 0; i < gi; ++i)
                for (std::uint32_t k = 0; k < 9; ++k)
                    for (std::uint32_t col = 0; col < 4; ++col)
                        for (std::uint32_t row = 0; row < 4; ++row) {
                            const std::uint32_t in = i * 4 + col, out = o * 4 + row;
                            // (hd_made.cpp keeps them in blocks of 16 outputs: [block][place][input][output in the block])
                            w.push_back(in < cin ? net.weight[l][static_cast<std::size_t>(out / 16) * 16 * cin * 9 + (static_cast<std::size_t>(k) * cin + in) * 16 + out % 16] : 0.0f);
                        }
        for (std::uint32_t o = 0; o < go; ++o) {
            for (std::uint32_t row = 0; row < 4; ++row) b.push_back(net.bias[l][o * 4 + row]);
            for (std::uint32_t row = 0; row < 4; ++row) b.push_back(net.slope[l].empty() ? 0.0f : net.slope[l][o * 4 + row]);
        }
    }
    const auto put = [&](const std::vector<float> &v) {
        const std::uint64_t bytes = v.size() * (half ? 2 : 4);
        WGPUBuffer buf = buffer(bytes, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        if (!buf) return buf;
        if (half) {
            std::vector<std::uint16_t> s(v.size());
            for (std::size_t i = 0; i < v.size(); ++i) s[i] = to_half(v[i]);
            wgpuQueueWriteBuffer(queue_, buf, 0, s.data(), bytes);
        } else wgpuQueueWriteBuffer(queue_, buf, 0, v.data(), bytes);
        return buf;
    };
    weights_ = put(w), bias_ = put(b);
    words_ = buffer(static_cast<std::uint64_t>(kSlots + 3 + 512) * kSlot, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    if (!weights_ || !bias_ || !words_) return release(), false;
    const auto layout = [&](std::uint32_t reads, std::uint32_t writes, bool dynamic) {
        std::vector<WGPUBindGroupLayoutEntry> e;
        for (std::uint32_t i = 0; i < 5; ++i) {
            if (i < 4 && !((reads | writes) >> i & 1u)) continue;
            WGPUBindGroupLayoutEntry x = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            x.binding = i;
            x.visibility = WGPUShaderStage_Compute;
            x.buffer.type = i == 4 ? WGPUBufferBindingType_Uniform : (writes >> i & 1u) ? WGPUBufferBindingType_Storage : WGPUBufferBindingType_ReadOnlyStorage;
            x.buffer.hasDynamicOffset = i == 4 && dynamic;
            e.push_back(x);
        }
        WGPUBindGroupLayoutDescriptor d = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        d.entryCount = e.size();
        d.entries = e.data();
        return wgpuDeviceCreateBindGroupLayout(device_, &d);
    };
    layer_layout_ = layout(1 | 4 | 8, 2, true);
    into_layout_ = layout(1, 2, false);
    mean_layout_ = layout(1 | 4, 2, false);
    outof_layout_ = layout(1 | 4 | 8, 2, false);
    const auto pipeline = [&](const std::string &text, const char *entry, WGPUBindGroupLayout l) -> WGPUComputePipeline {
        WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
        src.code = WGPUStringView{text.data(), text.size()};
        WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &src.chain;
        WGPUShaderModule module = wgpuDeviceCreateShaderModule(device_, &md);
        if (!module) return nullptr;
        WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pd.bindGroupLayoutCount = 1;
        pd.bindGroupLayouts = &l;
        WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(device_, &pd);
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = pl;
        cd.compute.module = module;
        cd.compute.entryPoint = view(entry);
        WGPUComputePipeline p = wgpuDeviceCreateComputePipeline(device_, &cd);
        wgpuPipelineLayoutRelease(pl);
        wgpuShaderModuleRelease(module);
        return p;
    };
    into_ = pipeline(into_text(half), "into", into_layout_);
    mean_ = pipeline(mean_text(half), "mean", mean_layout_);
    outof_ = pipeline(outof_text(half), "outof", outof_layout_);
    layer_ = pipeline(layer_text(half), "layer", layer_layout_);
    fill_ = pipeline(fill_text(), "fill", into_layout_);
    if (!into_ || !mean_ || !outof_ || !layer_ || !fill_) return release(), false;
    return true;
}

const char *over_text() {
    return "struct O { w: u32, h: u32, to: u32, pitch: u32 }\n"
           "@group(0) @binding(0) var<storage, read> src: array<u32>;\n"
           "@group(0) @binding(1) var<storage, read_write> dst: array<u32>;\n"
           "@group(0) @binding(4) var<uniform> p: O;\n"
           "@compute @workgroup_size(8, 8)\n"
           "fn over(@builtin(global_invocation_id) g: vec3<u32>) {\n"
           "    if (g.x >= p.w || g.y >= p.h) { return; }\n"
           "    let s = src[g.y * p.w + g.x];\n"
           "    let k = 255u - (s >> 24u);\n"
           "    if (k == 255u) { return; }\n"
           "    let at = p.to + g.y * p.pitch + g.x;\n"
           "    let d = dst[at];\n"
           "    let under = (vec3<u32>(d & 255u, (d >> 8u) & 255u, (d >> 16u) & 255u) * k + 127u) / 255u;\n"
           "    let c = min(under + vec3<u32>(s & 255u, (s >> 8u) & 255u, (s >> 16u) & 255u), vec3<u32>(255u));\n"
           "    dst[at] = c.x | (c.y << 8u) | (c.z << 16u) | (d & 0xFF000000u);\n"
           "}\n";
}

bool Over::init(WGPUDevice device) {
    if (pipe_) return true;
    device_ = device;
    WGPUBindGroupLayoutEntry e[3];
    const WGPUBufferBindingType kind[3] = {WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Uniform};
    for (std::uint32_t i = 0; i < 3; ++i) e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, e[i].binding = i == 2 ? 4 : i, e[i].visibility = WGPUShaderStage_Compute, e[i].buffer.type = kind[i];
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3, ld.entries = e;
    layout_ = wgpuDeviceCreateBindGroupLayout(device_, &ld);
    if (!layout_) return false;
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = view(over_text());
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &src.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device_, &md);
    if (!module) return release(), false;
    WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pd.bindGroupLayoutCount = 1, pd.bindGroupLayouts = &layout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(device_, &pd);
    WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cd.layout = pl, cd.compute.module = module, cd.compute.entryPoint = view("over");
    pipe_ = wgpuDeviceCreateComputePipeline(device_, &cd);
    wgpuPipelineLayoutRelease(pl), wgpuShaderModuleRelease(module);
    if (!pipe_) release();
    return pipe_ != nullptr;
}

void Over::release() {
    if (pipe_) wgpuComputePipelineRelease(pipe_), pipe_ = nullptr;
    if (layout_) wgpuBindGroupLayoutRelease(layout_), layout_ = nullptr;
}

void Over::run(WGPUCommandEncoder enc, const std::vector<std::uint32_t> &words, std::uint32_t w, std::uint32_t h, WGPUBuffer out, std::uint32_t to, std::uint32_t pitch) {
    if (!pipe_ || !w || !h || words.size() < static_cast<std::size_t>(w) * h) return;
    const std::uint32_t p[4] = {w, h, to, pitch};
    const auto filled = [&](const void *data, std::uint64_t bytes, WGPUBufferUsage use) {
        WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
        d.usage = use, d.size = bytes, d.mappedAtCreation = true;
        WGPUBuffer b = wgpuDeviceCreateBuffer(device_, &d);
        if (!b) return b;
        if (void *at = wgpuBufferGetMappedRange(b, 0, bytes)) std::memcpy(at, data, bytes);
        wgpuBufferUnmap(b);
        return b;
    };
    WGPUBuffer from = filled(words.data(), static_cast<std::uint64_t>(w) * h * 4, WGPUBufferUsage_Storage), what = filled(p, sizeof p, WGPUBufferUsage_Uniform);
    if (from && what) {
        WGPUBindGroupEntry e[3];
        const WGPUBuffer b[3] = {from, out, what};
        for (std::uint32_t i = 0; i < 3; ++i) e[i] = WGPU_BIND_GROUP_ENTRY_INIT, e[i].binding = i == 2 ? 4 : i, e[i].buffer = b[i], e[i].size = WGPU_WHOLE_SIZE;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = layout_, d.entryCount = 3, d.entries = e;
        if (WGPUBindGroup g = wgpuDeviceCreateBindGroup(device_, &d)) {
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
            wgpuComputePassEncoderSetPipeline(pass, pipe_);
            wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(pass, (w + 7) / 8, (h + 7) / 8, 1);
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
            wgpuBindGroupRelease(g);
        }
    }
    if (from) wgpuBufferRelease(from);
    if (what) wgpuBufferRelease(what);
}

const char *even_text() {
    return "struct O { n: u32, to: u32, pitch: u32, shift: u32 }\n"
           "@group(0) @binding(0) var<storage, read> src: array<vec2<u32>>;\n"
           "@group(0) @binding(1) var<storage, read_write> dst: array<u32>;\n"
           "@group(0) @binding(4) var<uniform> p: O;\n"
           "@compute @workgroup_size(64)\n"
           "fn even(@builtin(global_invocation_id) g: vec3<u32>) {\n"
           "    if (g.x >= p.n) { return; }\n"
           "    let t = src[g.x];\n"
           "    let s = 1u << p.shift;\n"
           "    let o = vec2<u32>(t.x & 0xFFFFu, t.x >> 16u) * s;\n"
           "    let f = (t.y & 0xFFFFu) * s;\n"
           "    let down = (t.y >> 31u) != 0u;\n"
           "    let along = select(1u, p.pitch, down);\n"
           "    let across = select(p.pitch, 1u, down);\n"
           "    let at = p.to + o.y * p.pitch + o.x;\n"
           "    let model = select(p.to + o.y * p.pitch + f, p.to + f * p.pitch + o.x, down);\n"
           "    for (var k = 0u; k < s; k = k + 1u) {\n"
           "        var sum = vec4<u32>();\n"
           "        for (var j = 0u; j < s; j = j + 1u) { let c = dst[model + k * across + j * along]; sum = sum + ((vec4<u32>(c) >> vec4<u32>(0u, 8u, 16u, 24u)) & vec4<u32>(255u)); }\n"
           "        let m = (sum + vec4<u32>(s / 2u)) >> vec4<u32>(p.shift);\n"
           "        for (var j = 0u; j < s; j = j + 1u) { dst[at + k * across + j * along] = m.x | (m.y << 8u) | (m.z << 16u) | (m.w << 24u); }\n"
           "    }\n"
           "}\n";
}

bool Even::init(WGPUDevice device) {
    if (pipe_) return true;
    device_ = device;
    WGPUBindGroupLayoutEntry e[3];
    const WGPUBufferBindingType kind[3] = {WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Uniform};
    for (std::uint32_t i = 0; i < 3; ++i) e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, e[i].binding = i == 2 ? 4 : i, e[i].visibility = WGPUShaderStage_Compute, e[i].buffer.type = kind[i];
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3, ld.entries = e;
    layout_ = wgpuDeviceCreateBindGroupLayout(device_, &ld);
    if (!layout_) return false;
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = view(even_text());
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &src.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device_, &md);
    if (!module) return release(), false;
    WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pd.bindGroupLayoutCount = 1, pd.bindGroupLayouts = &layout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(device_, &pd);
    WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cd.layout = pl, cd.compute.module = module, cd.compute.entryPoint = view("even");
    pipe_ = wgpuDeviceCreateComputePipeline(device_, &cd);
    wgpuPipelineLayoutRelease(pl), wgpuShaderModuleRelease(module);
    if (!pipe_) release();
    return pipe_ != nullptr;
}

void Even::release() {
    if (pipe_) wgpuComputePipelineRelease(pipe_), pipe_ = nullptr;
    if (layout_) wgpuBindGroupLayoutRelease(layout_), layout_ = nullptr;
}

void Even::run(WGPUCommandEncoder enc, const std::vector<Texel> &texels, WGPUBuffer out, std::uint32_t to, std::uint32_t pitch, std::uint32_t shift) {
    if (!pipe_) return;
    for (int down = 0; down < 2; ++down) {   // (the columns after the rows: they read what the rows wrote)
        std::vector<Texel> some;
        for (const Texel &t : texels) if (static_cast<int>(t.from >> 31) == down) some.push_back(t);
        if (some.empty() || some.size() > 65535u * 64u) continue;
        const std::uint32_t p[4] = {static_cast<std::uint32_t>(some.size()), to, pitch, shift};
        const auto filled = [&](const void *data, std::uint64_t bytes, WGPUBufferUsage use) {
            WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
            d.usage = use, d.size = bytes, d.mappedAtCreation = true;
            WGPUBuffer b = wgpuDeviceCreateBuffer(device_, &d);
            if (!b) return b;
            if (void *at = wgpuBufferGetMappedRange(b, 0, bytes)) std::memcpy(at, data, bytes);
            wgpuBufferUnmap(b);
            return b;
        };
        WGPUBuffer from = filled(some.data(), some.size() * sizeof(Texel), WGPUBufferUsage_Storage), what = filled(p, sizeof p, WGPUBufferUsage_Uniform);
        if (from && what) {
            WGPUBindGroupEntry e[3];
            const WGPUBuffer b[3] = {from, out, what};
            for (std::uint32_t i = 0; i < 3; ++i) e[i] = WGPU_BIND_GROUP_ENTRY_INIT, e[i].binding = i == 2 ? 4 : i, e[i].buffer = b[i], e[i].size = WGPU_WHOLE_SIZE;
            WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            d.layout = layout_, d.entryCount = 3, d.entries = e;
            if (WGPUBindGroup g = wgpuDeviceCreateBindGroup(device_, &d)) {
                WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
                wgpuComputePassEncoderSetPipeline(pass, pipe_);
                wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
                wgpuComputePassEncoderDispatchWorkgroups(pass, (p[0] + 63) / 64, 1, 1);
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                wgpuBindGroupRelease(g);
            }
        }
        if (from) wgpuBufferRelease(from);
        if (what) wgpuBufferRelease(what);
    }
}

void Net::drop_groups() {
    for (WGPUBindGroup *g : {&first_, &ab_, &ba_, &in_, &off_, &out_})
        if (*g) wgpuBindGroupRelease(*g), *g = nullptr;
}

void Net::release() {
    drop_groups();
    for (WGPUBuffer *b : {&weights_, &bias_, &a_, &b_, &i_, &words_})
        if (*b) wgpuBufferRelease(*b), *b = nullptr;
    for (WGPUComputePipeline *p : {&layer_, &into_, &mean_, &outof_, &fill_})
        if (*p) wgpuComputePipelineRelease(*p), *p = nullptr;
    for (WGPUBindGroupLayout *l : {&layer_layout_, &into_layout_, &mean_layout_, &outof_layout_})
        if (*l) wgpuBindGroupLayoutRelease(*l), *l = nullptr;
    room_ = small_ = 0;
}

void Net::rest() {   // the big buffers go while nothing is made
    drop_groups();
    for (WGPUBuffer *b : {&a_, &b_, &i_})
        if (*b) wgpuBufferRelease(*b), *b = nullptr;
    room_ = small_ = 0;
}

WGPUBindGroup Net::group(WGPUBindGroupLayout layout, WGPUBuffer b0, WGPUBuffer b1, WGPUBuffer b2, WGPUBuffer b3, std::uint64_t uniform, std::uint64_t size) const {
    WGPUBindGroupEntry e[5];
    std::uint32_t n = 0;
    const WGPUBuffer b[4] = {b0, b1, b2, b3};
    for (std::uint32_t i = 0; i < 4; ++i) {
        if (!b[i]) continue;
        e[n] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[n].binding = i, e[n].buffer = b[i], e[n].size = WGPU_WHOLE_SIZE, ++n;
    }
    e[n] = WGPU_BIND_GROUP_ENTRY_INIT;
    e[n].binding = 4, e[n].buffer = words_, e[n].offset = uniform, e[n].size = size, ++n;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = layout;
    d.entryCount = n;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(device_, &d);
}

void Net::put(WGPUBuffer buffer, std::uint64_t at, const void *data, std::uint64_t bytes) {
    WGPUBuffer from = nullptr;
    if (through_) {
        WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
        d.usage = WGPUBufferUsage_CopySrc, d.size = bytes, d.mappedAtCreation = true;
        from = wgpuDeviceCreateBuffer(device_, &d);
    }
    if (!from) return wgpuQueueWriteBuffer(queue_, buffer, at, data, bytes);
    if (void *to = wgpuBufferGetMappedRange(from, 0, bytes)) std::memcpy(to, data, bytes);
    wgpuBufferUnmap(from);
    wgpuCommandEncoderCopyBufferToBuffer(through_, from, 0, buffer, at, bytes);
    wgpuBufferRelease(from);
}

void Net::place(WGPUCommandEncoder enc, const std::vector<Place> &out) {
    const std::size_t many = std::min<std::size_t>(out.size(), 256);
    const std::uint64_t base = static_cast<std::uint64_t>(kSlots + 3) * kSlot;
    next_ = pieces();
    if (!many) return;
    std::vector<std::uint8_t> all(many * kSlot);
    for (std::size_t k = 0; k < many; ++k) {
        const Place &o = out[k];
        const std::uint32_t v[12] = {w_, h_, o.left, o.top, o.width, o.height, o.step, o.alpha, o.at, o.pitch, o.mode, o.hi};
        std::memcpy(all.data() + k * kSlot, v, sizeof v);
    }
    put(words_, base, all.data(), all.size());
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    {
        WGPUBindGroup g = group(mean_layout_, i_, (layers_ & 1u) ? b_ : a_, (layers_ & 1u) ? a_ : b_, nullptr, base, 48);   // (into the buffer the last layer read: it is done with)
        wgpuComputePassEncoderSetPipeline(pass, mean_);
        wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (w_ + 7) / 8, (h_ + 7) / 8, 1);
        wgpuBindGroupRelease(g);
    }
    wgpuComputePassEncoderSetPipeline(pass, outof_);
    for (std::size_t k = 0; k < many; ++k) {
        WGPUBindGroup g = group(outof_layout_, i_, out[k].buffer, (layers_ & 1u) ? a_ : b_, (layers_ & 1u) ? b_ : a_, base + k * kSlot, 48);
        wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (out[k].width + 7) / 8, (out[k].height + 7) / 8, 1);
        wgpuBindGroupRelease(g);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
}

void Net::fill_all(WGPUCommandEncoder enc, WGPUBuffer in, const std::vector<Fill> &texels, WGPUBuffer out) {
    const std::size_t many = std::min<std::size_t>(texels.size(), 256);
    const std::uint64_t base = static_cast<std::uint64_t>(kSlots + 3 + 256) * kSlot;
    if (!many) return;
    std::vector<std::uint8_t> all(many * kSlot);
    for (std::size_t k = 0; k < many; ++k) {
        const std::uint32_t v[8] = {texels[k].w, texels[k].h, texels[k].at, texels[k].shift, texels[k].to, 0, 0, 0};
        std::memcpy(all.data() + k * kSlot, v, sizeof v);
    }
    put(words_, base, all.data(), all.size());
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, fill_);
    for (std::size_t k = 0; k < many; ++k) {
        WGPUBindGroup g = group(into_layout_, in, out, nullptr, nullptr, base + k * kSlot, 32);
        wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, ((texels[k].w << texels[k].shift) + 15) / 16, ((texels[k].h << texels[k].shift) + 15) / 16, 1);
        wgpuBindGroupRelease(g);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
}

bool Net::begin(WGPUBuffer in, std::uint32_t at, std::uint32_t w, std::uint32_t h, const Place &out, std::uint32_t split) {
    if (!layer_ || !w || !h || w % kSide || h % kSide || !in || !out.buffer || !split || split > groups_ / kMany || layers_ * split > kSlots) return false;
    const std::uint64_t pixels = static_cast<std::uint64_t>(w + 2) * (h + 2), one = half_ ? 8 : 16;
    if (pixels * groups_ * one > room_) {
        rest();
        room_ = pixels * groups_ * one;
        small_ = pixels * one;
        const WGPUBufferUsage use = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        a_ = buffer(room_, use), b_ = buffer(room_, use), i_ = buffer(small_, use);
        if (!a_ || !b_ || !i_) return rest(), false;
        first_ = group(layer_layout_, i_, a_, weights_, bias_, 0, 32);
        ab_ = group(layer_layout_, a_, b_, weights_, bias_, 0, 32);
        ba_ = group(layer_layout_, b_, a_, weights_, bias_, 0, 32);
    } else if (pixels * one > small_) {
        return false;
    }
    if (in_) wgpuBindGroupRelease(in_), in_ = nullptr;
    if (out_) wgpuBindGroupRelease(out_), out_ = nullptr;
    if (off_) wgpuBindGroupRelease(off_), off_ = nullptr;
    in_ = group(into_layout_, in, i_, nullptr, nullptr, static_cast<std::uint64_t>(kSlots) * kSlot, 16);
    out_ = group(outof_layout_, i_, out.buffer, (layers_ & 1u) ? a_ : b_, (layers_ & 1u) ? b_ : a_, static_cast<std::uint64_t>(kSlots + 1) * kSlot, 48);
    off_ = group(mean_layout_, i_, (layers_ & 1u) ? b_ : a_, (layers_ & 1u) ? a_ : b_, nullptr, static_cast<std::uint64_t>(kSlots + 1) * kSlot, 48);
    if (!in_ || !out_ || !off_ || !first_ || !ab_ || !ba_) return false;
    if (w != w_ || h != h_ || split != split_) {
        std::vector<std::uint32_t> p(static_cast<std::size_t>(layers_) * split * (kSlot / 4));
        for (std::uint32_t l = 0; l < layers_; ++l)
            for (std::uint32_t s = 0; s < split; ++s) {
                const Layer &y = info_[l];
                const std::uint32_t v[8] = {w, h, y.in, y.out, y.weights, y.bias, l + 1 == layers_ ? 1u : 0u, y.out / kMany * s / split};
                std::memcpy(p.data() + static_cast<std::size_t>(l * split + s) * (kSlot / 4), v, sizeof v);
            }
        put(words_, 0, p.data(), p.size() * 4);
        w_ = w, h_ = h, split_ = split;
    }
    const std::uint32_t e[4] = {w, h, at, 0};
    put(words_, static_cast<std::uint64_t>(kSlots) * kSlot, e, sizeof e);
    const std::uint32_t o[12] = {w, h, out.left, out.top, out.width, out.height, out.step, out.alpha, out.at, out.pitch, out.mode, out.hi};
    put(words_, static_cast<std::uint64_t>(kSlots + 1) * kSlot, o, sizeof o);
    out_w_ = out.width, out_h_ = out.height, out_mode_ = out.mode;
    next_ = 0, ++count_;
    return true;
}

bool Net::encode(WGPUCommandEncoder enc, std::uint32_t pieces, const WGPUPassTimestampWrites *times) {
    const std::uint32_t total = this->pieces();
    if (next_ >= total) return true;
    if (!next_) {   // the spare pixels round the picture are zero in both buffers: the last picture was another size, or left its last layer there
        const std::uint64_t used = static_cast<std::uint64_t>(w_ + 2) * (h_ + 2) * groups_ * (half_ ? 8 : 16);
        wgpuCommandEncoderClearBuffer(enc, a_, 0, used);
        wgpuCommandEncoderClearBuffer(enc, b_, 0, used);
    }
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    cd.timestampWrites = times;
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    for (; pieces && next_ < total; --pieces, ++next_) {
        if (!next_) {
            wgpuComputePassEncoderSetPipeline(pass, into_);
            wgpuComputePassEncoderSetBindGroup(pass, 0, in_, 0, nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(pass, (w_ + 2 + 7) / 8, (h_ + 2 + 7) / 8, 1);
        } else if (next_ + 1 == total) {
            if (!out_mode_) {
                wgpuComputePassEncoderSetPipeline(pass, mean_);
                wgpuComputePassEncoderSetBindGroup(pass, 0, off_, 0, nullptr);
                wgpuComputePassEncoderDispatchWorkgroups(pass, (w_ + 7) / 8, (h_ + 7) / 8, 1);
            }
            wgpuComputePassEncoderSetPipeline(pass, outof_);
            wgpuComputePassEncoderSetBindGroup(pass, 0, out_, 0, nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(pass, (out_w_ + 7) / 8, (out_h_ + 7) / 8, 1);
        } else {
            const std::uint32_t slot = next_ - 1, l = slot / split_, s = slot % split_, offset = slot * kSlot;
            const std::uint32_t many = info_[l].out / kMany, n = many * (s + 1) / split_ - many * s / split_;
            wgpuComputePassEncoderSetPipeline(pass, layer_);
            wgpuComputePassEncoderSetBindGroup(pass, 0, !l ? first_ : (l & 1u) ? ab_ : ba_, 1, &offset);
            if (n) wgpuComputePassEncoderDispatchWorkgroups(pass, (w_ / kSide + kGroup - 1) / kGroup, (h_ / kSide + kGroup - 1) / kGroup, n);
        }
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    return next_ >= total;
}

void Net::fill(WGPUCommandEncoder enc, WGPUBuffer in, std::uint32_t at, std::uint32_t w, std::uint32_t h, std::uint32_t shift, WGPUBuffer out, std::uint32_t to) {
    const std::uint64_t slot = static_cast<std::uint64_t>(kSlots + 2) * kSlot;
    const std::uint32_t v[8] = {w, h, at, shift, to, 0, 0, 0};
    put(words_, slot, v, sizeof v);
    WGPUBindGroup g = group(into_layout_, in, out, nullptr, nullptr, slot, sizeof v);
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, fill_);
    wgpuComputePassEncoderSetBindGroup(pass, 0, g, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, ((w << shift) + 15) / 16, ((h << shift) + 15) / 16, 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    wgpuBindGroupRelease(g);
}

}
