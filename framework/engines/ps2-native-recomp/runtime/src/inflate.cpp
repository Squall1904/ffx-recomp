#include "inflate.hpp"

#include <cstring>

namespace ps2 {

// Canonical Huffman table construction (Huff::build, decode_huff) and RFC 1951 block
// decoding in inflate_rfc1951 are derived from Mark Adler's puff.c / puff.h
// (zlib contrib/puff, version 2.3). This is an altered version, rewritten in C++.
//
// Copyright (C) 2002-2013 Mark Adler, all rights reserved
// version 2.3, 21 Jan 2013
//
// This software is provided 'as-is', without any express or implied
// warranty.  In no event will the author be held liable for any damages
// arising from the use of this software.
//
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
//
// 1. The origin of this software must not be misrepresented; you must not
//    claim that you wrote the original software. If you use this software
//    in a product, an acknowledgment in the product documentation would be
//    appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
//    misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.
//
// Mark Adler    madler@alumni.caltech.edu
bool inflate_rfc1951(const std::uint8_t *src, std::size_t src_len, std::vector<std::uint8_t> &out) {
    std::size_t bit_pos = 0;
    const std::size_t total_bits = src_len * 8;
    const auto read_bits = [&](int n) -> std::uint32_t {
        std::uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            if (bit_pos >= total_bits) return 0;
            v |= static_cast<std::uint32_t>((src[bit_pos >> 3] >> (bit_pos & 7)) & 1u) << i;
            ++bit_pos;
        }
        return v;
    };
    struct Huff {
        std::uint16_t counts[16] = {};
        std::uint16_t symbols[320] = {};
        void build(const std::uint8_t *lengths, int n) {
            std::memset(counts, 0, sizeof counts);
            for (int i = 0; i < n; ++i)
                if (lengths[i] < 16) ++counts[lengths[i]];
            counts[0] = 0;
            std::uint16_t offs[16] = {};
            for (int i = 1; i < 15; ++i) offs[i + 1] = offs[i] + counts[i];
            for (int i = 0; i < n; ++i)
                if (lengths[i]) symbols[offs[lengths[i]]++] = static_cast<std::uint16_t>(i);
        }
    };
    const auto decode_huff = [&](const Huff &h) -> int {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= static_cast<int>(read_bits(1));
            int count = h.counts[len];
            if (code - count < first) return h.symbols[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    };
    static const int kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const int kClOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

    while (bit_pos < total_bits) {
        const std::uint32_t bfinal = read_bits(1);
        const std::uint32_t btype = read_bits(2);
        if (btype == 0) {
            bit_pos = (bit_pos + 7) & ~static_cast<std::size_t>(7);
            if (bit_pos + 32 > total_bits) return false;
            const std::size_t byte_pos = bit_pos >> 3;
            const std::uint16_t len = static_cast<std::uint16_t>(src[byte_pos] | (src[byte_pos + 1] << 8));
            bit_pos += 32;
            if ((bit_pos >> 3) + len > src_len) return false;
            out.insert(out.end(), src + (bit_pos >> 3), src + (bit_pos >> 3) + len);
            bit_pos += static_cast<std::size_t>(len) * 8;
        } else if (btype == 1 || btype == 2) {
            Huff lit_huff, dist_huff;
            if (btype == 1) {
                std::uint8_t lit_lens[288], dist_lens[32];
                for (int i = 0; i < 144; ++i) lit_lens[i] = 8;
                for (int i = 144; i < 256; ++i) lit_lens[i] = 9;
                for (int i = 256; i < 280; ++i) lit_lens[i] = 7;
                for (int i = 280; i < 288; ++i) lit_lens[i] = 8;
                for (int i = 0; i < 32; ++i) dist_lens[i] = 5;
                lit_huff.build(lit_lens, 288);
                dist_huff.build(dist_lens, 32);
            } else {
                const int hlit = static_cast<int>(read_bits(5)) + 257;
                const int hdist = static_cast<int>(read_bits(5)) + 1;
                const int hclen = static_cast<int>(read_bits(4)) + 4;
                std::uint8_t cl_lens[19] = {};
                for (int i = 0; i < hclen; ++i) cl_lens[kClOrder[i]] = static_cast<std::uint8_t>(read_bits(3));
                Huff cl_huff;
                cl_huff.build(cl_lens, 19);
                std::uint8_t lens[320] = {};
                int idx = 0;
                while (idx < hlit + hdist) {
                    const int sym = decode_huff(cl_huff);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lens[idx++] = static_cast<std::uint8_t>(sym);
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        const int rep = static_cast<int>(read_bits(2)) + 3;
                        const std::uint8_t prev = lens[idx - 1];
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = prev;
                    } else if (sym == 17) {
                        const int rep = static_cast<int>(read_bits(3)) + 3;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = 0;
                    } else {
                        const int rep = static_cast<int>(read_bits(7)) + 11;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = 0;
                    }
                }
                lit_huff.build(lens, hlit);
                dist_huff.build(lens + hlit, hdist);
            }
            for (;;) {
                const int sym = decode_huff(lit_huff);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back(static_cast<std::uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int li = sym - 257;
                    if (li >= 29) return false;
                    const int length = kLenBase[li] + static_cast<int>(read_bits(kLenExtra[li]));
                    const int di = decode_huff(dist_huff);
                    if (di < 0 || di >= 30) return false;
                    const std::size_t dist = static_cast<std::size_t>(kDistBase[di] + read_bits(kDistExtra[di]));
                    if (dist == 0 || dist > out.size()) return false;
                    for (int k = 0; k < length; ++k) out.push_back(out[out.size() - dist]);
                }
            }
        } else {
            return false;
        }
        if (bfinal) break;
    }
    return true;
}

}  // namespace ps2
