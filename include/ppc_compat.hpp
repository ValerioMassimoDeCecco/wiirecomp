#pragma once
#include <bit>
#include <cstdint>

namespace WiiPort {

// Some callers pass both words to a stub that expects a precomputed fallback.
template <typename ReadWord>
bool IsIncompleteClz64Call(uint32_t pc, uint32_t target, ReadWord read) {
    uint32_t limit = 0, cr = 0;
    if (pc < 8 || !read(pc - 8, limit) || limit != 0x38A00040 ||
        !read(pc - 4, cr) || (cr & 0xFC0007FFu) != 0x4C000182u) return false;
    static constexpr uint32_t stub[] = {
        0x2C030000, 0x4182000C, 0x7C630034, 0x4E800020, 0x7C832378, 0x4E800020
    };
    for (uint32_t i = 0; i < sizeof(stub) / sizeof(stub[0]); ++i) {
        uint32_t word = 0;
        if (!read(target + i * 4, word) || word != stub[i]) return false;
    }
    return true;
}

inline uint32_t CountLeadingZeros64(uint32_t hi, uint32_t lo) {
    return hi ? (uint32_t)std::countl_zero(hi) : 32u + (uint32_t)std::countl_zero(lo);
}

} // namespace WiiPort
