// Regression test for include/rel_loader.hpp.
//
// usage: test_rel_loader <path-to-test_module.rel>
//
// The REL is produced by tools/generate_test_rel.py and contains one slot for
// every relocation type supported by the loader. The test copies it into a
// fake MEM2, applies it and verifies each patched word.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "rel_loader.hpp"

using namespace WiiPort;

namespace {

int g_failures = 0;

void Check(bool condition, const char* what, int line) {
    if (!condition) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

uint32_t ReadBe32(const std::vector<uint8_t>& memory, size_t offset) {
    CHECK(offset + 4 <= memory.size());
    if (offset + 4 > memory.size()) return 0;
    return ((uint32_t)memory[offset] << 24) | ((uint32_t)memory[offset + 1] << 16) |
           ((uint32_t)memory[offset + 2] << 8) | memory[offset + 3];
}

} // namespace

int main(int argc, char** argv) {
    const char* relPath = (argc > 1) ? argv[1] : "test_module.rel";

    RelModuleLoader loader;
    CHECK(loader.LoadFromFile(relPath, "test_module.rel"));
    if (!loader.error.empty()) {
        std::printf("load error: %s\n", loader.error.c_str());
    }
    if (g_failures != 0) return 1;

    CHECK(loader.moduleId == 0x01020304u);
    CHECK(loader.header.numSections == 4);
    CHECK(loader.header.bssSize == 0x100u);
    CHECK(loader.header.prologSection == 1);
    CHECK(loader.header.bssSection == 3);
    CHECK(loader.moduleName == "test_module");
    CHECK((loader.sectionSizes[1] == 0x100u));
    CHECK((loader.sectionSizes[2] == 0x40u));
    CHECK((loader.sectionSizes[3] == 0x100u));

    // Fake MEM2: 4 MB, module at +1 MB, bss at +3 MB.
    constexpr uint32_t kLoadAddress = 0x90010000u;
    constexpr uint32_t kBssAddress = 0x90030000u;
    std::vector<uint8_t> mem2(4u * 1024u * 1024u, 0xAA);

    RelMemoryView memory;
    memory.mem2 = mem2.data();
    memory.mem2Size = mem2.size();

    CHECK(loader.Apply(memory, kLoadAddress, kBssAddress));
    if (!loader.error.empty()) {
        std::printf("apply error: %s\n", loader.error.c_str());
    }
    if (g_failures != 0) return 1;

    CHECK(loader.baseAddress == kLoadAddress);
    CHECK(loader.bssAddress == kBssAddress);
    CHECK(loader.relocationCount == 14u);
    CHECK(loader.skippedImports == 0u);
    CHECK(loader.unknownRelocations == 0u);

    const uint32_t textOffset = loader.sectionFileOffsets[1];
    const uint32_t dataOffset = loader.sectionFileOffsets[2];
    const uint32_t textAddress = kLoadAddress + textOffset;
    const uint32_t dataAddress = kLoadAddress + dataOffset;
    const size_t imageBase = kLoadAddress - 0x90000000u;

    CHECK(loader.sectionAddresses[1] == textAddress);
    CHECK(loader.sectionAddresses[2] == dataAddress);
    CHECK(loader.sectionAddresses[3] == kBssAddress);
    CHECK(loader.prologAddress == textAddress);
    CHECK(loader.epilogAddress == textAddress + 4u);

    // Sections were copied verbatim.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x00) == 0x38601234u);
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x04) == 0x4E800020u);
    CHECK(ReadBe32(mem2, imageBase + dataOffset + 0x00) == 0x11223344u);
    CHECK(ReadBe32(mem2, imageBase + dataOffset + 0x3C) == 0x11223380u);

    // BSS was zeroed and does not overlap the image.
    bool bssZero = true;
    for (uint32_t i = 0; i < 0x100u; ++i) {
        if (mem2[kBssAddress - 0x90000000u + i] != 0) bssZero = false;
    }
    CHECK(bssZero);

    const uint32_t symbol0 = dataAddress + 0x00u;
    const uint32_t symbol4 = dataAddress + 0x04u;
    const uint32_t symbol8 = dataAddress + 0x08u;
    const uint32_t symbolC = dataAddress + 0x0Cu;
    const uint32_t symbol10 = dataAddress + 0x10u;
    const uint32_t symbol14 = dataAddress + 0x14u;
    const uint32_t symbol18 = dataAddress + 0x18u;
    const uint32_t symbol1C = dataAddress + 0x1Cu;
    const uint32_t symbol20 = dataAddress + 0x20u;
    const uint32_t symbol24 = dataAddress + 0x24u;
    const uint32_t symbol28 = dataAddress + 0x28u;
    const uint32_t symbol2C = dataAddress + 0x2Cu;
    const uint32_t symbol30 = dataAddress + 0x30u;

    // 0x08 R_PPC_ADDR32 -> .data + 0x00
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x08) == symbol0);

    // 0x0C R_PPC_ADDR16_LO -> low half of .data + 0x04, opcode preserved.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x0C) == (0x60630000u | (symbol4 & 0xFFFFu)));

    // 0x10 R_PPC_ADDR16_HA -> adjusted high half of .data + 0x08.
    {
        uint32_t ha = ((symbol8 >> 16) + ((symbol8 & 0x8000u) ? 1u : 0u)) & 0xFFFFu;
        CHECK(ReadBe32(mem2, imageBase + textOffset + 0x10) == (0x3C600000u | ha));
    }

    // 0x14 R_PPC_REL24 -> branch displacement to .data + 0x0C (link bit kept).
    {
        uint32_t delta = symbolC - (textAddress + 0x14u);
        uint32_t expected = (0x48000001u & ~0x03FFFFFCu) | (delta & 0x03FFFFFCu);
        CHECK(ReadBe32(mem2, imageBase + textOffset + 0x14) == expected);
    }

    // 0x18 R_PPC_ADDR16_HI -> high half of .data + 0x10.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x18) == (0x64630000u | ((symbol10 >> 16) & 0xFFFFu)));

    // 0x1C R_PPC_ADDR16 -> low half of .data + 0x14.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x1C) == (0x38630000u | (symbol14 & 0xFFFFu)));

    // 0x20 R_PPC_ADDR24 -> low 24 bits of .data + 0x18.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x20) ==
          ((0x48000000u & ~0x03FFFFFCu) | (symbol18 & 0x03FFFFFCu)));

    // 0x24 R_PPC_ADDR14 -> low 14 bits of .data + 0x1C.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x24) ==
          ((0x41820000u & ~0x0000FFFCu) | (symbol1C & 0x0000FFFCu)));

    // 0x28 R_PPC_REL14 -> branch displacement to .data + 0x20.
    {
        uint32_t delta = symbol20 - (textAddress + 0x28u);
        uint32_t expected = (0x41820000u & ~0x0000FFFCu) | (delta & 0x0000FFFCu);
        CHECK(ReadBe32(mem2, imageBase + textOffset + 0x28) == expected);
    }

    // 0x2C R_PPC_ADDR14_BRTAKEN -> .data + 0x24 with the branch hint set.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x2C) ==
          (((0x41820000u & ~0x0000FFFCu) | (symbol24 & 0x0000FFFCu)) | 0x00200000u));

    // 0x30 R_PPC_ADDR14_BRNTAKEN -> .data + 0x28 with the branch hint cleared.
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x30) ==
          (((0x41A20000u & ~0x0000FFFCu) | (symbol28 & 0x0000FFFCu)) & ~0x00200000u));

    // 0x34 R_PPC_REL14_BRTAKEN -> branch displacement to .data + 0x2C, hint set.
    {
        uint32_t delta = symbol2C - (textAddress + 0x34u);
        uint32_t expected = ((0x41820000u & ~0x0000FFFCu) | (delta & 0x0000FFFCu)) | 0x00200000u;
        CHECK(ReadBe32(mem2, imageBase + textOffset + 0x34) == expected);
    }

    // 0x38 R_PPC_REL14_BRNTAKEN -> branch displacement to .data + 0x30, hint cleared.
    {
        uint32_t delta = symbol30 - (textAddress + 0x38u);
        uint32_t expected = ((0x41A20000u & ~0x0000FFFCu) | (delta & 0x0000FFFCu)) & ~0x00200000u;
        CHECK(ReadBe32(mem2, imageBase + textOffset + 0x38) == expected);
    }

    // 0x40 R_PPC_ADDR32 from the main.dol import (absolute addend).
    CHECK(ReadBe32(mem2, imageBase + textOffset + 0x40) == 0x80003100u);

    if (g_failures != 0) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("rel_loader: all checks passed (14 relocations, 4 sections)\n");
    return 0;
}
