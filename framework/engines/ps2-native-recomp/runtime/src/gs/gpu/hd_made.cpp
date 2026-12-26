// Pictures of the game made four times as large on the player's PC: a small network of 3x3 layers with 64 channels (Real-ESRGAN's
// SRVGGNetCompact, "realesr-general-x4v3", BSD-3-Clause, Copyright (c) 2021 Xintao Wang) run on the processor. The first layer takes the
// picture's three colours, every layer but the last ends in a PReLU, the last one gives 48 values a pixel: a 4 x 4 square of three
// colours, added to the pixel's own colour. A painted background of 512 x 448 is 278 thousand million multiply-adds.
#include "hd_made.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define HD_X64 1
#endif

namespace hdmade {
void (*thread_start)() = nullptr;

namespace {

constexpr std::uint32_t kBlock = 16;   // output channels worked out together

float half_to_float(std::uint16_t h) {
    const std::uint32_t sign = (h & 0x8000u) << 16;
    std::uint32_t exp = (h >> 10) & 31u, man = h & 1023u, bits;
    if (exp == 0) {
        if (!man) bits = sign;
        else {
            exp = 113;
            while (!(man & 1024u)) man <<= 1, --exp;
            bits = sign | (exp << 23) | ((man & 1023u) << 13);
        }
    } else if (exp == 31) bits = sign | 0x7F800000u | (man << 13);
    else bits = sign | ((exp + 112) << 23) | (man << 13);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// One row of one layer. in: the three rows of the picture before it (cin values a pixel, one spare pixel each side), out: cout values a pixel.
// w: per block of kBlock outputs, per input place (row, column, channel), kBlock weights.
void row_plain(const float *const in[3], std::uint32_t cin, float *out, std::uint32_t cout, std::uint32_t width, const float *w, const float *b, const float *s) {
    for (std::uint32_t o = 0; o < cout; o += kBlock) {
        const float *wb = w + static_cast<std::size_t>(o) * cin * 9;
        for (std::uint32_t x = 0; x < width; ++x) {
            float acc[kBlock];
            for (std::uint32_t c = 0; c < kBlock; ++c) acc[c] = b[o + c];
            const float *p = wb;
            for (int r = 0; r < 3; ++r) {
                const float *src = in[r] + static_cast<std::size_t>(x) * cin;
                for (std::uint32_t k = 0; k < cin * 3; ++k, p += kBlock)
                    for (std::uint32_t c = 0; c < kBlock; ++c) acc[c] += src[k] * p[c];
            }
            float *d = out + static_cast<std::size_t>(x) * cout + o;
            for (std::uint32_t c = 0; c < kBlock; ++c) d[c] = s && acc[c] < 0.0f ? acc[c] * s[o + c] : acc[c];
        }
    }
}

#ifdef HD_X64
template <int N>
__attribute__((target("avx2,fma"), always_inline)) inline void some_avx2(const float *const in[3], std::uint32_t cin, float *out, std::uint32_t cout, std::uint32_t o,
                                                                        const float *wb, const float *b, const float *s) {
    __m256 lo[N], hi[N];
    const __m256 b0 = _mm256_loadu_ps(b + o), b1 = _mm256_loadu_ps(b + o + 8);
#pragma GCC unroll 6
    for (int i = 0; i < N; ++i) lo[i] = b0, hi[i] = b1;
    const float *p = wb;
    for (int r = 0; r < 3; ++r) {
        const float *src = in[r];
        for (std::uint32_t k = 0; k < cin * 3; ++k, p += kBlock) {
            const __m256 w0 = _mm256_loadu_ps(p), w1 = _mm256_loadu_ps(p + 8);
#pragma GCC unroll 6
            for (int i = 0; i < N; ++i) {
                const __m256 v = _mm256_broadcast_ss(src + k + static_cast<std::size_t>(i) * cin);
                lo[i] = _mm256_fmadd_ps(v, w0, lo[i]);
                hi[i] = _mm256_fmadd_ps(v, w1, hi[i]);
            }
        }
    }
    if (s) {
        const __m256 s0 = _mm256_loadu_ps(s + o), s1 = _mm256_loadu_ps(s + o + 8);
        for (int i = 0; i < N; ++i) {
            lo[i] = _mm256_blendv_ps(lo[i], _mm256_mul_ps(lo[i], s0), lo[i]);
            hi[i] = _mm256_blendv_ps(hi[i], _mm256_mul_ps(hi[i], s1), hi[i]);
        }
    }
    for (int i = 0; i < N; ++i) {
        _mm256_storeu_ps(out + static_cast<std::size_t>(i) * cout + o, lo[i]);
        _mm256_storeu_ps(out + static_cast<std::size_t>(i) * cout + o + 8, hi[i]);
    }
}

__attribute__((target("avx2,fma"))) void row_avx2(const float *const in[3], std::uint32_t cin, float *out, std::uint32_t cout, std::uint32_t width, const float *w,
                                                  const float *b, const float *s) {
    for (std::uint32_t o = 0; o < cout; o += kBlock) {
        const float *wb = w + static_cast<std::size_t>(o) * cin * 9;
        std::uint32_t x = 0;
        for (; x + 6 <= width; x += 6) {
            const float *const at[3] = {in[0] + static_cast<std::size_t>(x) * cin, in[1] + static_cast<std::size_t>(x) * cin, in[2] + static_cast<std::size_t>(x) * cin};
            some_avx2<6>(at, cin, out + static_cast<std::size_t>(x) * cout, cout, o, wb, b, s);
        }
        for (; x < width; ++x) {
            const float *const at[3] = {in[0] + static_cast<std::size_t>(x) * cin, in[1] + static_cast<std::size_t>(x) * cin, in[2] + static_cast<std::size_t>(x) * cin};
            some_avx2<1>(at, cin, out + static_cast<std::size_t>(x) * cout, cout, o, wb, b, s);
        }
    }
}
#endif

using RowFn = void (*)(const float *const[3], std::uint32_t, float *, std::uint32_t, std::uint32_t, const float *, const float *, const float *);
RowFn pick_row() {
#ifdef HD_X64
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) return row_avx2;
#endif
    return row_plain;
}

// A picture of values with a border of one zero pixel all round.
struct Field {
    std::uint32_t c = 0, w = 0, h = 0;
    std::vector<float> v;
    void size(std::uint32_t c_, std::uint32_t w_, std::uint32_t h_) {
        c = c_, w = w_, h = h_;
        v.assign(static_cast<std::size_t>(w + 2) * (h + 2) * c, 0.0f);
    }
    float *row(std::uint32_t y) { return v.data() + static_cast<std::size_t>(y + 1) * (w + 2) * c + c; }       // first real pixel of a row
    const float *before(std::uint32_t y) const { return v.data() + static_cast<std::size_t>(y) * (w + 2) * c; }  // the row above y, from its spare pixel
};

template <class F>
void rows(std::uint32_t h, unsigned threads, F f) {
    if (threads <= 1) {
        for (std::uint32_t y = 0; y < h; ++y) f(y);
        return;
    }
    std::atomic<std::uint32_t> next{0};
    const auto work = [&](bool mine) {
        if (!mine && thread_start) thread_start();
        for (std::uint32_t y; (y = next.fetch_add(4)) < h;)
            for (std::uint32_t e = std::min(h, y + 4); y < e; ++y) f(y);
    };
    std::vector<std::thread> t;
    for (unsigned i = 1; i < threads; ++i) t.emplace_back(work, false);
    work(true);
    for (auto &x : t) x.join();
}

}

// The file: "HDM1", channels, layers (u32 each), then per layer: outputs, inputs, weights [output][input][3][3], biases and, but for the
// last layer, slopes, all as 16-bit floats.
bool Net::load(const std::string &path) {
    std::FILE *f = ps2::os::open(path.c_str(), "rb");
    if (!f) return false;
    std::vector<std::uint8_t> d;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    d.resize(n > 0 ? static_cast<std::size_t>(n) : 0);
    const bool ok = d.size() > 12 && std::fread(d.data(), 1, d.size(), f) == d.size();
    std::fclose(f);
    if (!ok || std::memcmp(d.data(), "HDM1", 4) != 0) return false;
    std::size_t at = 4;
    const auto u32 = [&] { std::uint32_t v = 0; if (at + 4 <= d.size()) std::memcpy(&v, d.data() + at, 4); at += 4; return v; };
    const auto half = [&] { std::uint16_t v = 0; if (at + 2 <= d.size()) std::memcpy(&v, d.data() + at, 2); at += 2; return half_to_float(v); };
    feat = u32(), layers = u32();
    if (feat % kBlock || feat > 256 || layers < 2 || layers > 256) return false;
    weight.assign(layers, {}), bias.assign(layers, {}), slope.assign(layers, {});
    for (std::uint32_t l = 0; l < layers; ++l) {
        const std::uint32_t out = u32(), in = u32();
        if (out != (l + 1 == layers ? 48u : feat) || in != (l ? feat : 3u)) return false;
        weight[l].resize(static_cast<std::size_t>(out) * in * 9);
        for (std::uint32_t o = 0; o < out; ++o)
            for (std::uint32_t i = 0; i < in; ++i)
                for (std::uint32_t k = 0; k < 9; ++k)
                    weight[l][static_cast<std::size_t>(o / kBlock) * kBlock * in * 9 + (static_cast<std::size_t>(k) * in + i) * kBlock + o % kBlock] = half();
        bias[l].resize(out);
        for (float &v : bias[l]) v = half();
        if (l + 1 < layers) {
            slope[l].resize(out);
            for (float &v : slope[l]) v = half();
        }
    }
    return at == d.size();
}

// The network clears away what is faint (the folds of a sleeve, the stains of a wall) and shifts the colours a little. What each texel has lost on average over its sixteen pixels, at most 16
// of 255, comes back, smoothed over the texels around (1 2 1): the lines stay the network's, the colours and the stains are the game's. (hd_gpu.cpp, mean and outof)
void give_back(const std::uint8_t *rgb, std::uint32_t w, std::uint32_t h, std::vector<std::uint8_t> &out, unsigned threads) {
    std::vector<float> lost(static_cast<std::size_t>(w) * h * 3), across(lost.size());
    rows(h, threads, [&](std::uint32_t y) {
        for (std::uint32_t x = 0; x < w; ++x)
            for (std::uint32_t c = 0; c < 3; ++c) {
                std::uint32_t sum = 0;
                for (std::uint32_t k = 0; k < 16; ++k) sum += out[((static_cast<std::size_t>(y) * 4 + k / 4) * w * 4 + x * 4 + k % 4) * 3 + c];
                lost[(static_cast<std::size_t>(y) * w + x) * 3 + c] = std::clamp(static_cast<float>(rgb[(static_cast<std::size_t>(y) * w + x) * 3 + c]) - static_cast<float>(sum) / 16.0f, -16.0f, 16.0f);
            }
    });
    rows(h, threads, [&](std::uint32_t y) {   // smoothed up and down, then sideways
        const float *a = lost.data() + static_cast<std::size_t>(y ? y - 1 : 0) * w * 3, *b = lost.data() + static_cast<std::size_t>(y) * w * 3, *d = lost.data() + static_cast<std::size_t>(std::min(h - 1, y + 1)) * w * 3;
        std::vector<float> line(static_cast<std::size_t>(w) * 3);
        for (std::size_t i = 0; i < line.size(); ++i) line[i] = (a[i] + 2 * b[i] + d[i]) / 4;
        float *to = across.data() + static_cast<std::size_t>(y) * w * 3;
        for (std::uint32_t x = 0; x < w; ++x)
            for (std::uint32_t c = 0; c < 3; ++c) to[x * 3 + c] = (line[(x ? x - 1 : 0) * 3 + c] + 2 * line[x * 3 + c] + line[std::min(w - 1, x + 1) * 3 + c]) / 4;
    });
    rows(h * 4, threads, [&](std::uint32_t y) {
        const float ty = std::max(0.0f, (static_cast<float>(y) + 0.5f) / 4 - 0.5f);
        const std::uint32_t y0 = static_cast<std::uint32_t>(ty), y1 = std::min(h - 1, y0 + 1);
        const float fy = ty - static_cast<float>(y0);
        const float *a = across.data() + static_cast<std::size_t>(y0) * w * 3, *b = across.data() + static_cast<std::size_t>(y1) * w * 3;
        std::uint8_t *to = out.data() + static_cast<std::size_t>(y) * w * 12;
        for (std::uint32_t x = 0; x < w * 4; ++x) {
            const float tx = std::max(0.0f, (static_cast<float>(x) + 0.5f) / 4 - 0.5f);
            const std::uint32_t x0 = static_cast<std::uint32_t>(tx), x1 = std::min(w - 1, x0 + 1);
            const float fx = tx - static_cast<float>(x0);
            for (std::uint32_t c = 0; c < 3; ++c, ++to) {
                const float back = (a[x0 * 3 + c] * (1 - fx) + a[x1 * 3 + c] * fx) * (1 - fy) + (b[x0 * 3 + c] * (1 - fx) + b[x1 * 3 + c] * fx) * fy;
                *to = static_cast<std::uint8_t>(std::clamp(static_cast<float>(*to) + back + 0.5f, 0.0f, 255.0f));
            }
        }
    });
}

bool upscale4(const Net &net, const std::uint8_t *rgb, std::uint32_t w, std::uint32_t h, std::vector<std::uint8_t> &out, unsigned threads, const volatile bool *stop) {
    static const RowFn row_fn = pick_row();
    if (net.layers < 2 || !w || !h) return false;
    Field a, b;
    a.size(3, w, h);
    for (std::uint32_t y = 0; y < h; ++y) {
        float *d = a.row(y);
        for (std::uint32_t x = 0; x < w * 3; ++x) d[x] = rgb[static_cast<std::size_t>(y) * w * 3 + x] / 255.0f;
    }
    for (std::uint32_t l = 0; l < net.layers; ++l) {
        if (stop && *stop) return false;
        const std::uint32_t cout = l + 1 == net.layers ? 48u : net.feat;
        if (b.c != cout || b.w != w || b.h != h) b.size(cout, w, h);   // (its border stays zero)
        rows(h, threads, [&](std::uint32_t y) {
            const float *const in[3] = {a.before(y), a.before(y + 1), a.before(y + 2)};
            row_fn(in, a.c, b.row(y), cout, w, net.weight[l].data(), net.bias[l].data(), net.slope[l].empty() ? nullptr : net.slope[l].data());
        });
        std::swap(a, b);
    }
    out.resize(static_cast<std::size_t>(w) * h * 48);
    rows(h, threads, [&](std::uint32_t y) {
        const float *s = a.row(y);
        for (std::uint32_t x = 0; x < w; ++x, s += 48)
            for (std::uint32_t c = 0; c < 3; ++c) {
                const float base = rgb[(static_cast<std::size_t>(y) * w + x) * 3 + c] / 255.0f;
                for (std::uint32_t k = 0; k < 16; ++k) {
                    const float v = (s[c * 16 + k] + base) * 255.0f + 0.5f;
                    out[((static_cast<std::size_t>(y) * 4 + k / 4) * w * 4 + x * 4 + k % 4) * 3 + c] = static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f));
                }
            }
    });
    return true;
}

bool soft_alpha(const std::uint32_t *texels, std::uint32_t w, std::uint32_t h, std::uint32_t pitch, std::uint32_t hi) {
    std::size_t all = 0, inner = 0;
    const auto faint = [&](const std::uint32_t *t) { const std::uint32_t a = *t >> 24; return a && a * 2 < hi; };
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t *t = texels + static_cast<std::size_t>(y) * pitch;
        for (std::uint32_t x = 0; x < w; ++x, ++t) {
            all += (*t >> 24) != 0;
            if (x && y && x + 1 < w && y + 1 < h && faint(t) && faint(t - 1) && faint(t + 1) && faint(t - pitch) && faint(t + pitch)) ++inner;
        }
    }
    return inner * 20 > all;
}

bool make_picture(const Net &net, const std::vector<std::uint32_t> &texels, std::uint32_t w, std::uint32_t h, std::uint32_t shift, std::vector<std::uint32_t> &out,
                  unsigned threads, const volatile bool *stop) {
    const std::size_t n = static_cast<std::size_t>(w) * h;
    if (!n || texels.size() < n || shift < 1 || shift > 2) return false;
    // The network sees the picture with a border of its own edge (kPad) and, where the texture is transparent, the colours of the solid
    // texels nearby: what lies hidden there (black, mostly) would come out as a dark rim.
    constexpr std::uint32_t kPad = 8;
    const std::uint32_t pw = w + 2 * kPad, ph = h + 2 * kPad;
    std::vector<std::uint8_t> known(n), next;
    std::vector<float> col(n * 3);
    std::uint32_t lo = 255, hi = 0;
    double mean[3] = {};
    std::size_t solid = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t a = texels[i] >> 24;
        lo = std::min(lo, a), hi = std::max(hi, a);
        known[i] = a > 0;
        for (int c = 0; c < 3; ++c) col[i * 3 + c] = known[i] ? static_cast<float>((texels[i] >> (8 * c)) & 255u) : 0.0f, mean[c] += col[i * 3 + c];
        solid += known[i];
    }
    if (!solid) return false;
    for (double &m : mean) m /= static_cast<double>(solid);
    for (int pass = 0; pass < 12 && solid < n; ++pass) {
        next = known;
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * w + x;
                if (known[i]) continue;
                float s[3] = {};
                int k = 0;
                for (std::uint32_t yy = y ? y - 1 : 0; yy <= std::min(h - 1, y + 1); ++yy)
                    for (std::uint32_t xx = x ? x - 1 : 0; xx <= std::min(w - 1, x + 1); ++xx) {
                        const std::size_t j = static_cast<std::size_t>(yy) * w + xx;
                        if (known[j]) s[0] += col[j * 3], s[1] += col[j * 3 + 1], s[2] += col[j * 3 + 2], ++k;
                    }
                if (!k) continue;
                for (int c = 0; c < 3; ++c) col[i * 3 + c] = s[c] / static_cast<float>(k);
                next[i] = 1, ++solid;
            }
        known.swap(next);
    }
    for (std::size_t i = 0; i < n; ++i)
        if (!known[i])
            for (int c = 0; c < 3; ++c) col[i * 3 + c] = static_cast<float>(mean[c]);
    const auto padded = [&](auto value) {
        std::vector<std::uint8_t> p(static_cast<std::size_t>(pw) * ph * 3);
        for (std::uint32_t y = 0; y < ph; ++y)
            for (std::uint32_t x = 0; x < pw; ++x) {
                const std::size_t i = static_cast<std::size_t>(std::min(h - 1, y < kPad ? 0 : y - kPad)) * w + std::min(w - 1, x < kPad ? 0 : x - kPad);
                for (int c = 0; c < 3; ++c) p[(static_cast<std::size_t>(y) * pw + x) * 3 + c] = value(i, c);
            }
        return p;
    };
    std::vector<std::uint8_t> big, big_a;
    if (!upscale4(net, padded([&](std::size_t i, int c) { return static_cast<std::uint8_t>(std::clamp(col[i * 3 + c] + 0.5f, 0.0f, 255.0f)); }).data(), pw, ph, big, threads, stop)) return false;
    give_back(padded([&](std::size_t i, int c) { return static_cast<std::uint8_t>(std::clamp(col[i * 3 + c] + 0.5f, 0.0f, 255.0f)); }).data(), pw, ph, big, threads);
    const bool cut = lo != hi;   // (one alpha for all of it stays as it is)
    const std::uint32_t least = cut && soft_alpha(texels.data(), w, h, w, hi) ? 4 : 20;
    if (cut && !upscale4(net, padded([&](std::size_t i, int) { return static_cast<std::uint8_t>(std::min(255u, (texels[i] >> 24) * 2u)); }).data(), pw, ph, big_a, threads, stop))
        return false;
    const std::uint32_t k = 1u << shift, step = 4u >> shift, ow = w * k, oh = h * k;
    out.assign(static_cast<std::size_t>(ow) * oh, 0);
    rows(oh, threads, [&](std::uint32_t y) {
        for (std::uint32_t x = 0; x < ow; ++x) {
            std::uint32_t s[3] = {}, a = 0;
            for (std::uint32_t yy = 0; yy < step; ++yy)
                for (std::uint32_t xx = 0; xx < step; ++xx) {
                    const std::size_t i = ((static_cast<std::size_t>(y) * step + yy + kPad * 4) * pw * 4 + x * step + xx + kPad * 4) * 3;
                    for (int c = 0; c < 3; ++c) s[c] += big[i + c];
                    if (cut) a += (big_a[i] + big_a[i + 1] + big_a[i + 2]) / 3;
                }
            const std::uint32_t d = step * step;
            for (auto &c : s) c = (c + d / 2) / d;
            std::uint32_t alpha = lo;
            if (cut) {
                a = (a + d / 2) / d;
                alpha = a < least ? 0u : std::min(std::max(hi, 128u), (a + 1) / 2);   // (a faint haze round the solid parts goes; not that of a glow, it would end in a line)
                if (a >= 253) alpha = hi <= 128 ? hi : 128u;
            }
            out[static_cast<std::size_t>(y) * ow + x] = s[0] | (s[1] << 8) | (s[2] << 16) | (alpha << 24);
        }
    });
    return true;
}

namespace {
// One 4 x 4 block of colours as BC1: the ends of the line through them (the axis they spread along), then the nearest of its four steps
void bc1_block(const std::uint32_t *px, std::uint8_t *out) {
    float m[3] = {}, cov[6] = {};
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 3; ++c) m[c] += static_cast<float>((px[i] >> (8 * c)) & 255u) / 16.0f;
    for (int i = 0; i < 16; ++i) {
        float d[3];
        for (int c = 0; c < 3; ++c) d[c] = static_cast<float>((px[i] >> (8 * c)) & 255u) - m[c];
        cov[0] += d[0] * d[0], cov[1] += d[0] * d[1], cov[2] += d[0] * d[2], cov[3] += d[1] * d[1], cov[4] += d[1] * d[2], cov[5] += d[2] * d[2];
    }
    float ax[3] = {1.0f, 1.0f, 1.0f};
    for (int it = 0; it < 6; ++it) {
        const float v[3] = {cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2], cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2], cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2]};
        const float l = std::max({std::fabs(v[0]), std::fabs(v[1]), std::fabs(v[2])});
        if (l < 1e-6f) break;
        for (int c = 0; c < 3; ++c) ax[c] = v[c] / l;
    }
    const float len = ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2];
    float t0 = 1e9f, t1 = -1e9f;
    for (int i = 0; i < 16; ++i) {
        float t = 0;
        for (int c = 0; c < 3; ++c) t += (static_cast<float>((px[i] >> (8 * c)) & 255u) - m[c]) * ax[c];
        t /= len, t0 = std::min(t0, t), t1 = std::max(t1, t);
    }
    float e0[3], e1[3];
    for (int c = 0; c < 3; ++c) e0[c] = m[c] + ax[c] * t1, e1[c] = m[c] + ax[c] * t0;
    std::uint32_t best = 0xFFFFFFFFu, b0 = 0, b1 = 0, bi = 0;
    for (int pass = 0; pass < 2; ++pass) {
        const auto pack = [](const float *e) {
            const auto q = [](float v, float n) { return static_cast<std::uint32_t>(std::clamp(v * n / 255.0f + 0.5f, 0.0f, n)); };
            return (q(e[0], 31) << 11) | (q(e[1], 63) << 5) | q(e[2], 31);
        };
        std::uint32_t c0 = pack(e0), c1 = pack(e1);
        if (c0 < c1) std::swap(c0, c1);
        int pal[4][3];
        const auto open = [](std::uint32_t v, int *p) { p[0] = static_cast<int>(((v >> 11) & 31u) * 255u / 31u), p[1] = static_cast<int>(((v >> 5) & 63u) * 255u / 63u), p[2] = static_cast<int>((v & 31u) * 255u / 31u); };
        open(c0, pal[0]), open(c1, pal[1]);
        for (int c = 0; c < 3; ++c) pal[2][c] = (2 * pal[0][c] + pal[1][c]) / 3, pal[3][c] = (pal[0][c] + 2 * pal[1][c]) / 3;
        std::uint32_t idx = 0, err = 0;
        float aa = 0, ab = 0, bb = 0, ax_[3] = {}, bx_[3] = {};
        static const float kShare[4] = {1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
        for (int i = 0; i < 16; ++i) {
            const int p[3] = {static_cast<int>(px[i] & 255u), static_cast<int>((px[i] >> 8) & 255u), static_cast<int>((px[i] >> 16) & 255u)};
            int bd = 1 << 30, bk = 0;
            for (int k = 0; k < (c0 == c1 ? 1 : 4); ++k) {
                const int d = (p[0] - pal[k][0]) * (p[0] - pal[k][0]) + (p[1] - pal[k][1]) * (p[1] - pal[k][1]) + (p[2] - pal[k][2]) * (p[2] - pal[k][2]);
                if (d < bd) bd = d, bk = k;
            }
            idx |= static_cast<std::uint32_t>(bk) << (2 * i), err += static_cast<std::uint32_t>(bd);
            const float a = kShare[bk], b = 1.0f - a;
            aa += a * a, ab += a * b, bb += b * b;
            for (int c = 0; c < 3; ++c) ax_[c] += a * p[c], bx_[c] += b * p[c];
        }
        if (err < best) best = err, b0 = c0, b1 = c1, bi = idx;
        const float det = aa * bb - ab * ab;   // the ends that fit those steps best
        if (std::fabs(det) < 1e-4f) break;
        for (int c = 0; c < 3; ++c) e0[c] = (ax_[c] * bb - bx_[c] * ab) / det, e1[c] = (bx_[c] * aa - ax_[c] * ab) / det;
    }
    out[0] = b0 & 255u, out[1] = b0 >> 8, out[2] = b1 & 255u, out[3] = b1 >> 8;
    for (int k = 0; k < 4; ++k) out[4 + k] = static_cast<std::uint8_t>(bi >> (8 * k));
}

void alpha_block(const std::uint32_t *px, std::uint8_t *out) {
    std::uint32_t hi = 0, lo = 255;
    for (int i = 0; i < 16; ++i) hi = std::max(hi, px[i] >> 24), lo = std::min(lo, px[i] >> 24);
    out[0] = static_cast<std::uint8_t>(hi), out[1] = static_cast<std::uint8_t>(lo);
    std::uint64_t bits = 0;
    if (hi > lo)
        for (int i = 0; i < 16; ++i) {
            const int a = static_cast<int>(px[i] >> 24);
            int bd = 1 << 30, bk = 0;
            for (int k = 0; k < 8; ++k) {
                const int v = k == 0 ? static_cast<int>(hi) : k == 1 ? static_cast<int>(lo) : static_cast<int>(((8 - k) * hi + (k - 1) * lo) / 7);
                if (std::abs(a - v) < bd) bd = std::abs(a - v), bk = k;
            }
            bits |= static_cast<std::uint64_t>(bk) << (3 * i);
        }
    for (int k = 0; k < 6; ++k) out[2 + k] = static_cast<std::uint8_t>(bits >> (8 * k));
}
}

bool write_dds(const std::string &path, const std::vector<std::uint32_t> &words, std::uint32_t w, std::uint32_t h, unsigned threads) {
    if (!w || !h || w % 4 || h % 4 || words.size() < static_cast<std::size_t>(w) * h) return false;
    bool alpha = false;
    for (std::size_t i = 0, n = static_cast<std::size_t>(w) * h; i < n && !alpha; ++i) alpha = (words[i] >> 24) != 0x80u;
    const std::uint32_t size = alpha ? 16 : 8, bw = w / 4, bh = h / 4;
    std::vector<std::uint8_t> d(128 + static_cast<std::size_t>(bw) * bh * size);
    const auto put = [&](std::size_t at, std::uint32_t v) { std::memcpy(d.data() + at, &v, 4); };
    std::memcpy(d.data(), "DDS ", 4);
    put(4, 124), put(8, 0x81007), put(12, h), put(16, w), put(20, bw * bh * size), put(76, 32), put(80, 4), put(108, 0x1000);
    std::memcpy(d.data() + 84, alpha ? "DXT5" : "DXT1", 4);
    rows(bh, threads, [&](std::uint32_t by) {
        for (std::uint32_t bx = 0; bx < bw; ++bx) {
            std::uint32_t px[16];
            for (int i = 0; i < 16; ++i) px[i] = words[(static_cast<std::size_t>(by) * 4 + i / 4) * w + bx * 4 + i % 4];
            std::uint8_t *o = d.data() + 128 + (static_cast<std::size_t>(by) * bw + bx) * size;
            if (alpha) alpha_block(px, o), o += 8;
            bc1_block(px, o);
        }
    });
    std::FILE *f = ps2::os::open(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(d.data(), 1, d.size(), f) == d.size();
    return (std::fclose(f) == 0) && ok;
}

}
