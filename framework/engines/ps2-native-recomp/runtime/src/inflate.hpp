// Unpacks what a .png or .zip holds (RFC 1951, "deflate"), added to `out`; false: damaged.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
namespace ps2 {
bool inflate_rfc1951(const std::uint8_t *src, std::size_t src_len, std::vector<std::uint8_t> &out);
}
