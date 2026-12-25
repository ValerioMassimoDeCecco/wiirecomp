#include "ppc_compat.hpp"
#include "wii_mouse_input.hpp"
#include <array>
#include <cstdio>

int main() {
    using namespace WiiPort;
    if (MouseDpadButtons(0.5f, 0.5f) != 0 ||
        MouseDpadButtons(0.1f, 0.1f) != 0x0009 ||
        MouseDpadButtons(0.9f, 0.9f) != 0x0006 ||
        MouseDpadButtons(0.5f, 0.9f) != 0x0004) return 1;
    if (CountLeadingZeros64(0, 0) != 64 ||
        CountLeadingZeros64(0, 1) != 63 ||
        CountLeadingZeros64(0, 0x80000000u) != 32 ||
        CountLeadingZeros64(1, 0) != 31 ||
        CountLeadingZeros64(0x80000000u, 0) != 0) {
        std::fprintf(stderr, "CountLeadingZeros64 failed\n");
        return 1;
    }

    std::array<uint32_t, 8> words = {
        0x38A00040, 0x4CC63182, 0x2C030000, 0x4182000C,
        0x7C630034, 0x4E800020, 0x7C832378, 0x4E800020
    };
    auto read = [&](uint32_t addr, uint32_t& word) {
        if ((addr & 3) || addr / 4 >= words.size()) return false;
        word = words[addr / 4];
        return true;
    };
    if (!IsIncompleteClz64Call(8, 8, read)) return 1;
    words[1] = 0;
    if (IsIncompleteClz64Call(8, 8, read)) return 1;
    words[1] = 0x4CC63182;
    words[7] = 0;
    if (IsIncompleteClz64Call(8, 8, read)) return 1;
    return 0;
}
