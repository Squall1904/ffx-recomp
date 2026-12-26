#include "film_reader.hpp"

#include "idct.hpp"
#include "tables.hpp"

#include <algorithm>
#include <cstring>

namespace ps2::ipu {

namespace {

using namespace tables;

constexpr std::uint32_t kSectorBytes = 2048, kSizesAt = 0x80, kHeaderMost = 64;   // (sectors)
constexpr std::uint8_t kMatrix[16] = {8, 16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37};

struct Look { unsigned bits = 0; std::vector<std::uint32_t> of; };          // length << 16 | value
struct LookDct { unsigned bits = 0; std::vector<Dct> of; };
template <std::size_t N> Look look(const Vlc (&t)[N]) {
    Look l;
    for (const Vlc &e : t) l.bits = std::max<unsigned>(l.bits, e.length);
    l.of.assign(std::size_t{1} << l.bits, 0);
    for (const Vlc &e : t)
        for (std::uint32_t i = 0; i < 1u << (l.bits - e.length); ++i) l.of[(static_cast<std::uint32_t>(e.code) << (l.bits - e.length)) | i] = static_cast<std::uint32_t>(e.length) << 16 | (e.value & 0xFFFFu);
    return l;
}
template <std::size_t N> LookDct look(const Dct (&t)[N]) {
    LookDct l;
    for (const Dct &e : t) l.bits = std::max<unsigned>(l.bits, e.length);
    l.of.assign(std::size_t{1} << l.bits, Dct{});
    for (const Dct &e : t)
        for (std::uint32_t i = 0; i < 1u << (l.bits - e.length); ++i) l.of[(static_cast<std::uint32_t>(e.code) << (l.bits - e.length)) | i] = e;
    return l;
}
struct Looks {
    Look step = look(kMbAddressIncrement), move = look(kMotionCode), dc[2] = {look(kDcSizeLuma), look(kDcSizeChroma)}, blocks = look(kCodedBlockPattern);
    LookDct dct[2] = {look(kDctTable0), look(kDctTable1)};
};
const Looks &looks() { static const Looks l; return l; }
constexpr std::uint8_t kSteps[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20, 22, 24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112};

struct Bits {   // most significant bit first; past the end there are zeros, and `over` says so
    const std::uint8_t *p;
    std::size_t bytes, at = 0;
    std::uint32_t peek(unsigned n) const {
        std::uint64_t v = 0;
        const std::size_t b = at >> 3;
        if (b + 8 <= bytes) { std::memcpy(&v, p + b, 8); v = __builtin_bswap64(v); }
        else for (std::size_t i = 0; i < 8; ++i) v = v << 8 | (b + i < bytes ? p[b + i] : 0u);
        return n ? static_cast<std::uint32_t>((v << (at & 7u)) >> (64 - n)) : 0u;
    }
    std::uint32_t get(unsigned n) { const std::uint32_t v = peek(n); at += n; return v; }
    bool over() const { return at > bytes * 8; }
    int code(const Look &l) {   // -1: no such code
        const std::uint32_t e = l.of[peek(l.bits)];
        if (!e) return -1;
        at += e >> 16;
        return static_cast<int>(e & 0xFFFFu);
    }
};

struct Kind { bool alternate, ones, curved; unsigned precision; };   // the scan, the second table of coefficients, the steps of the scale that are not even, and how fine the DC is

// One block of 8 x 8, as BDEC decodes it (ipu.cpp decode_block)
bool block(Bits &b, const Kind &k, const std::uint8_t *weights, bool intra, unsigned qsc, int channel, int (&dc)[3], std::int16_t *out) {
    const std::uint8_t *scan = k.alternate ? kAlternate : kZigzag;
    const bool one = intra && k.ones;
    const LookDct &table = looks().dct[one ? 1 : 0];
    const int scale = k.curved ? kSteps[qsc & 31u] : static_cast<int>(qsc) * 2;
    alignas(32) int f[64] = {};
    int sum = 0, index = 0;
    const auto put = [&](int at, int v) {
        if (!v) return;
        const int r = scan[at], sign = v > 0 ? 1 : -1;
        const int x = std::clamp(intra ? (v * weights[r] * scale * 2) / 32 : ((2 * v + sign) * weights[r] * scale) / 32, -2048, 2047);
        f[r] = x, sum += x;
    };
    if (intra) {
        const int size = b.code(looks().dc[channel ? 1 : 0]);
        if (size < 0) return false;
        if (size) {
            const int v = static_cast<int>(b.get(static_cast<unsigned>(size)));
            dc[channel] = static_cast<std::int16_t>(dc[channel] + (v < 1 << (size - 1) ? v + 1 - (1 << size) : v));
        }
        f[0] = std::clamp(dc[channel] * (8 >> k.precision), -2048, 2047), sum = f[0], index = 1;
    } else if (b.peek(1)) {
        put(0, b.get(2) & 1u ? -1 : 1);
        index = 1;
    }
    for (;;) {
        if (index && (one ? b.peek(4) == 6u : b.peek(2) == 2u)) { b.at += one ? 4 : 2; break; }
        const Dct &e = table.of[b.peek(table.bits)];
        if (!e.length || b.over()) return false;
        b.at += e.length;
        int run = e.run, level = e.level;
        if (e.run == kEscape) {
            run = static_cast<int>(b.get(6));
            const int v = static_cast<int>(b.get(12));
            level = v & 0x800 ? v - 0x1000 : v;
        } else if (b.get(1)) {
            level = -level;
        }
        index += run;
        if (index >= 64) return false;
        put(index++, level);
    }
    if (!(sum & 1)) f[63] += f[63] & 1 ? -1 : 1;
    idct(f, out);
    return true;
}
// Six blocks: four of brightness side by side in 16 x 16, two of colour
bool macroblock(Bits &b, const Kind &k, const std::uint8_t *weights, bool intra, unsigned qsc, int (&dc)[3], std::int16_t *raw) {
    unsigned which = 0x3F;
    if (!intra) {
        const int c = b.code(looks().blocks);
        if (c < 0) return false;
        which = static_cast<unsigned>(c) & 0xFFu;
    }
    std::int16_t blocks[6][64] = {};
    for (int i = 0; i < 6; ++i)
        if (which & (32u >> i))
            if (!block(b, k, weights, intra, qsc, i < 4 ? 0 : i - 3, dc, blocks[i])) return false;
    for (int y = 0; y < 8; ++y) {
        std::memcpy(raw + y * 16, blocks[0] + y * 8, 16), std::memcpy(raw + y * 16 + 8, blocks[1] + y * 8, 16);
        std::memcpy(raw + (y + 8) * 16, blocks[2] + y * 8, 16), std::memcpy(raw + (y + 8) * 16 + 8, blocks[3] + y * 8, 16);
    }
    std::memcpy(raw + 256, blocks[4], 128), std::memcpy(raw + 320, blocks[5], 128);
    return true;
}
std::uint8_t byte_of(int v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 255)); }
std::uint32_t u32(const std::uint8_t *p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }

}  // namespace

std::vector<std::uint32_t> film_sizes(const std::uint8_t *p, std::size_t size) {
    std::vector<std::uint32_t> out;
    if (size < kSizesAt + 8 || std::memcmp(p, kMatrix, sizeof kMatrix) != 0) return out;
    for (std::size_t at = kSizesAt; at + 4 <= size; at += 4) {
        const std::uint32_t n = u32(p + at);
        if (!n) return out;
        if (n < 64 || n > 1u << 20) break;
        out.push_back(n);
    }
    out.clear();   // (no end to it)
    return out;
}

std::vector<FilmAt> find_films(const ReadSectors &read, std::uint32_t sectors, const std::function<bool(double)> &at) {
    std::vector<FilmAt> out;
    constexpr std::uint32_t kAtOnce = 4096;   // 8 MB
    std::vector<std::uint8_t> b((kAtOnce + kHeaderMost) * static_cast<std::size_t>(kSectorBytes));
    for (std::uint32_t s = 0; s < sectors;) {
        const std::uint32_t n = std::min(kAtOnce + kHeaderMost, sectors - s);
        if (!read(s, n, b.data())) std::memset(b.data(), 0, b.size());   // (a part that cannot be read has no films)
        std::uint32_t next = s + std::min(kAtOnce, n);
        for (std::uint32_t i = 0; i < std::min(kAtOnce, n); ++i) {
            const std::uint8_t *p = b.data() + i * static_cast<std::size_t>(kSectorBytes);
            if (p[0] != kMatrix[0] || std::memcmp(p, kMatrix, sizeof kMatrix) != 0) continue;
            FilmAt f;
            f.sizes = film_sizes(p, (n - i) * static_cast<std::size_t>(kSectorBytes));
            if (f.sizes.empty()) continue;
            f.sector = s + i, f.data = f.sector + static_cast<std::uint32_t>((kSizesAt + (f.sizes.size() + 1) * 4 + kSectorBytes - 1) / kSectorBytes);
            std::uint64_t all = 0;
            for (const std::uint32_t v : f.sizes) all += v;
            next = std::max<std::uint32_t>(next, f.data + static_cast<std::uint32_t>(all / kSectorBytes));   // (nothing begins inside a film)
            i = f.data - s + static_cast<std::uint32_t>(all / kSectorBytes);
            out.push_back(std::move(f));
        }
        s = next;
        if (at && !at(static_cast<double>(s) / sectors)) break;
    }
    return out;
}

FilmReader::FilmReader(ReadSectors read, const FilmAt &film) : read_(std::move(read)), film_(film) {
    std::uint64_t at = 0;
    for (const std::uint32_t n : film_.sizes) starts_.push_back(at), at += n;
    std::vector<std::uint8_t> head(kSectorBytes);
    if (!read_(film_.sector, 1, head.data())) film_.sizes.clear();
    std::memcpy(intra_, head.data(), 64), std::memcpy(other_, head.data() + 64, 64);   // (row by row)
}

bool FilmReader::load(std::size_t picture, std::vector<std::uint8_t> &bytes) {
    const std::uint64_t from = starts_[picture];
    const std::uint32_t skip = static_cast<std::uint32_t>(from % kSectorBytes), size = film_.sizes[picture], count = (skip + size + kSectorBytes - 1) / kSectorBytes;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(count) * kSectorBytes);
    if (!read_(film_.data + static_cast<std::uint32_t>(from / kSectorBytes), count, raw.data())) return false;
    bytes.assign(raw.begin() + skip, raw.begin() + skip + size);
    return true;
}

bool FilmReader::whole(std::size_t picture) {
    std::vector<std::uint8_t> b;
    return picture < film_.sizes.size() && load(picture, b) && b.size() > 16 && b[8] == 0;
}

bool FilmReader::seek(std::size_t picture) {
    if (picture >= film_.sizes.size()) return false;
    std::size_t from = picture;
    while (from && !whole(from)) --from;
    if (from != picture && (!load(from, bytes_) || !decode(bytes_, false))) return false;
    at_ = picture;
    return true;
}

bool FilmReader::decode(const std::vector<std::uint8_t> &bytes, bool show) {
    if (bytes.size() < 32) return false;
    const std::uint8_t *h = bytes.data();
    const bool alone = h[8] == 0;
    const std::uint32_t w = h[11], tall = h[12], size = std::min<std::uint32_t>(u32(h), static_cast<std::uint32_t>(bytes.size() - 16)), count = w * tall;
    if (!w || !tall || w > 64 || tall > 64) return false;
    if (w != mbs_x_ || tall != mbs_y_) {
        if (!alone) return false;
        mbs_x_ = w, mbs_y_ = tall, last_.assign(static_cast<std::size_t>(count) * 384, 0), now_.assign(static_cast<std::size_t>(count) * 384, 0);
    }
    Kind k{(h[14] & 1u) != 0, true, (h[15] & 1u) != 0, (h[15] >> 1) & 3u};
    Bits b{bytes.data() + 16, size};
    int dc[3];
    const auto reset = [&] { dc[0] = dc[1] = dc[2] = 128 << k.precision; };
    reset();
    const Looks &l = looks();
    if (alone) {
        for (std::uint32_t i = 0; i < count; ++i) {
            if (b.code(l.step) < 0) return false;
            std::int16_t *raw = last_.data() + static_cast<std::size_t>(i) * 384;
            if (!macroblock(b, k, intra_, true, h[9], dc, raw)) return false;
        }
        if (show) for (std::size_t i = 0; i < last_.size(); ++i) now_[i] = byte_of(last_[i]);
        return true;
    }
    if (!show) return true;
    std::int16_t raw[384], nothing[2][384];
    std::fill(nothing[0], nothing[0] + 256, std::int16_t{0}), std::fill(nothing[0] + 256, nothing[0] + 384, std::int16_t{128});   // (outside the picture: black)
    int kind = b.code(l.step);
    for (std::uint32_t i = 0; kind != 4; ++i) {
        if (kind < 0 || i >= count) return false;
        int skip;
        do skip = b.code(l.step); while (skip == 0x23);
        if (skip < 0) return false;
        int mx = 0, my = 0;
        if (kind & 1) {
            int v[4];
            for (int &c : v) if ((c = b.code(l.move)) < 0) return false; else c = static_cast<std::int16_t>(c);
            mx = static_cast<std::int16_t>(v[0] * 16 + v[2]), my = static_cast<std::int16_t>(v[1] * 16 + v[3]);
        }
        std::uint8_t *to = now_.data() + static_cast<std::size_t>(i) * 384;
        if (kind == 2) {
            if (!macroblock(b, k, intra_, true, h[9], dc, raw)) return false;
            for (int n = 0; n < 384; ++n) to[n] = byte_of(raw[n]);
        } else if (kind == 1 || kind == 3) {
            if (kind == 3) std::memset(raw, 0, sizeof raw);
            else if (!macroblock(b, k, other_, false, h[10], dc, raw)) return false;
            const int x = static_cast<int>(i % w) * 16 + mx, y = static_cast<int>(i / w) * 16 + my, bx = x >> 4, by = y >> 4, fx = x & 15, fy = y & 15;
            const std::int16_t *from[2][2];
            for (int r = 0; r < 2; ++r)
                for (int c = 0; c < 2; ++c) {
                    const int cx = bx + c, cy = by + r;
                    from[r][c] = cx < 0 || cy < 0 || cx >= static_cast<int>(w) || cy >= static_cast<int>(tall) ? nothing[0] : last_.data() + (static_cast<std::size_t>(cy) * w + static_cast<std::size_t>(cx)) * 384;
                }
            for (int q = 0; q < 16; ++q)
                for (int p = 0; p < 16; ++p) {
                    const int u = fx + p, v = fy + q;
                    to[q * 16 + p] = byte_of(raw[q * 16 + p] + from[v >> 4][u >> 4][(v & 15) * 16 + (u & 15)]);
                }
            const int hx = fx >> 1, hy = fy >> 1;
            for (int plane = 256; plane < 384; plane += 64)
                for (int q = 0; q < 8; ++q)
                    for (int p = 0; p < 8; ++p) {
                        const int u = hx + p, v = hy + q;
                        to[plane + q * 8 + p] = byte_of(raw[plane + q * 8 + p] + from[v >> 3][u >> 3][plane + (v & 7) * 8 + (u & 7)]);
                    }
        }
        kind = b.code(l.step);
    }
    return true;
}

bool FilmReader::next(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    if (at_ >= film_.sizes.size() || !load(at_, bytes_) || !decode(bytes_, true)) return false;
    ++at_;
    width = mbs_x_ * 16, height = mbs_y_ * 16;
    rgba.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t my = 0; my < mbs_y_; ++my)
        for (std::uint32_t mx = 0; mx < mbs_x_; ++mx) {   // (as CSC, ipu.cpp convert_block)
            const std::uint8_t *raw = now_.data() + (static_cast<std::size_t>(my) * mbs_x_ + mx) * 384;
            for (std::uint32_t y = 0; y < 16; ++y) {
                std::uint32_t *to = rgba.data() + static_cast<std::size_t>(my * 16 + y) * width + mx * 16;
                const std::uint8_t *cb_row = raw + 256 + y / 2 * 8, *cr_row = raw + 320 + y / 2 * 8;
                for (std::uint32_t x = 0; x < 16; ++x) {
                    const int cb = cb_row[x / 2] - 128, cr = cr_row[x / 2] - 128, lum = 149 * std::max(0, raw[y * 16 + x] - 16);
                    const std::uint32_t r = byte_of((lum + 204 * cr + 64) >> 7), g = byte_of((lum - 50 * cb - 104 * cr + 64) >> 7), bl = byte_of((lum + 258 * cb + 64) >> 7);
                    to[x] = r | g << 8 | bl << 16 | 0x80000000u;
                }
            }
        }
    return true;
}

}  // namespace ps2::ipu
