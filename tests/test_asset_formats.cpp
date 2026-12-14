// Test per loader RSO, archivio U8 (.arc), TPL e directory BRRES.
// Tutti i file sono costruiti sinteticamente in memoria.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "rso_loader.hpp"
#include "u8_archive.hpp"
#include "tpl_parser.hpp"

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

namespace {

void Put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off + 0] = (uint8_t)(v >> 24); b[off + 1] = (uint8_t)(v >> 16);
    b[off + 2] = (uint8_t)(v >> 8); b[off + 3] = (uint8_t)v;
}
void Put16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off + 0] = (uint8_t)(v >> 8); b[off + 1] = (uint8_t)v;
}
uint32_t Get32(const std::vector<uint8_t>& b, size_t off) {
    return ((uint32_t)b[off] << 24) | ((uint32_t)b[off + 1] << 16) |
           ((uint32_t)b[off + 2] << 8) | (uint32_t)b[off + 3];
}
// Voce di relocation RSO: {offset u32, symbol u24 BE, type u8, symbolOffset u32}
void PutReloc(std::vector<uint8_t>& b, size_t off, uint32_t patchOff, uint32_t symId, uint8_t type, uint32_t symOff) {
    Put32(b, off + 0, patchOff);
    b[off + 4] = (uint8_t)((symId >> 16) & 0xFF);
    b[off + 5] = (uint8_t)((symId >> 8) & 0xFF);
    b[off + 6] = (uint8_t)(symId & 0xFF);
    b[off + 7] = type;
    Put32(b, off + 8, symOff);
}

std::vector<uint8_t> BuildRso() {
    std::vector<uint8_t> b(0x180, 0);
    // Header
    Put32(b, 0x08, 4);        // numSections
    Put32(b, 0x0C, 0x58);     // sectionInfoOffset
    Put32(b, 0x10, 0x170);    // nameOffset
    Put32(b, 0x14, 9);        // nameSize
    Put32(b, 0x18, 1);        // version
    Put32(b, 0x1C, 0x10);     // bssSize
    b[0x20] = 1;              // prologSection
    Put32(b, 0x30, 0xE0); Put32(b, 0x34, 36);   // relInt
    Put32(b, 0x38, 0x108); Put32(b, 0x3C, 24);  // relExt
    Put32(b, 0x40, 0x120); Put32(b, 0x44, 16);  // expSym
    Put32(b, 0x48, 0x148);                      // expNames
    Put32(b, 0x4C, 0x130); Put32(b, 0x50, 24);  // impSym
    Put32(b, 0x54, 0x150);                      // impNames
    std::memcpy(&b[0x170], "test.rso", 9);
    // Section info: null, .text@0x80/0x40, .data@0xC0/0x20, .bss(off0)/0x10
    Put32(b, 0x58 + 8, 0x80); Put32(b, 0x58 + 12, 0x40);
    Put32(b, 0x58 + 16, 0xC0); Put32(b, 0x58 + 20, 0x20);
    Put32(b, 0x58 + 28, 0x10);
    // Contenuti patchabili
    Put32(b, 0x98, 0xDEADBEEFu); // esterno risolto
    Put32(b, 0x9C, 0xCAFEBABEu); // esterno mancante
    Put32(b, 0xA0, 0x48000000u); // branch
    // Rilocazioni interne
    PutReloc(b, 0xE0, 0x90, 2, 1, 4);       // ADDR32 -> data+4
    PutReloc(b, 0xEC, 0xA0, 1, 10, 0);      // REL24 -> text+0
    PutReloc(b, 0xF8, 0xC0, 1, 4, 0x10);    // ADDR16_LO -> text+0x10
    // Rilocazioni esterne
    PutReloc(b, 0x108, 0x98, 0, 1, 0);      // -> ExtFunc
    PutReloc(b, 0x114, 0x9C, 1, 1, 0);      // -> MissingSym
    // Export: MyFunc (nameOff 0, offset 0x20, sezione 1)
    Put32(b, 0x120, 0); Put32(b, 0x124, 0x20); Put32(b, 0x128, 1);
    std::memcpy(&b[0x148], "MyFunc", 7);
    // Import: ExtFunc, MissingSym (12 byte/entry)
    Put32(b, 0x130, 0); Put32(b, 0x13C, 8);
    std::memcpy(&b[0x150], "ExtFunc", 8);
    std::memcpy(&b[0x158], "MissingSym", 11);
    return b;
}

void TestRso() {
    std::vector<uint8_t> file = BuildRso();
    RsoModuleLoader loader;
    CHECK(loader.Parse(file.data(), file.size(), "test.rso"));
    CHECK(loader.importSymbols.size() == 2 && loader.importSymbols[0] == "ExtFunc");
    CHECK(loader.exportSymbols.size() == 1 && loader.exportSymbols[0] == "MyFunc");

    std::vector<uint8_t> mem1(0x10000, 0), mem2(0x10000, 0);
    RelMemoryView view{mem1.data(), mem1.size(), mem2.data(), mem2.size()};
    std::unordered_map<std::string, uint32_t> resolver{{"ExtFunc", 0x80001234u}};
    CHECK(loader.Apply(view, 0x80004000u, resolver));

    auto wordAt = [&](uint32_t guest) -> uint32_t {
        return Get32(mem1, guest - 0x80000000u);
    };
    CHECK(wordAt(0x80004000u + 0x90) == 0x800040C4u); // data+4
    CHECK(wordAt(0x80004000u + 0x98) == 0x80001234u); // risolto da resolver
    CHECK(wordAt(0x80004000u + 0x9C) == 0xCAFEBABEu); // non risolto: invariato
    CHECK(wordAt(0x80004000u + 0xA0) == 0x4BFFFFE0u); // REL24 -0x20
    CHECK(mem1[0x4000 + 0xC0] == 0x40 && mem1[0x4000 + 0xC1] == 0x90); // ADDR16_LO
    CHECK(loader.relocationCount == 4);
    CHECK(loader.skippedImports == 1);
    CHECK(loader.prologAddress == 0x80004080u);
    auto exports = loader.GetExports();
    CHECK(exports.count("MyFunc") && exports["MyFunc"] == 0x80004080u + 0x20u);
    std::printf("ok: RSO\n");
}

std::vector<uint8_t> BuildU8() {
    std::vector<uint8_t> b(89, 0);
    b[0] = 0x55; b[1] = 0x38; b[2] = 0x1A; b[3] = 0x01;
    Put32(b, 4, 48);   // node table size (4 nodi)
    Put32(b, 8, 89);   // total size
    Put32(b, 12, 80);  // data offset
    auto node = [&](int i, uint32_t typeName, uint32_t a, uint32_t c) {
        size_t o = 16 + (size_t)i * 12;
        Put32(b, o, typeName); Put32(b, o + 4, a); Put32(b, o + 8, c);
    };
    node(0, (1u << 24) | 0, 4, 0);  // root
    node(1, (1u << 24) | 1, 3, 0);  // dir "a" (parent 0, fine a indice 3)
    node(2, 3, 5, 0);               // file f.txt size5 dataRel0
    node(3, 9, 4, 5);               // file g.bin size4 dataRel5
    b[64 + 0] = 0;
    std::memcpy(&b[64 + 1], "a", 2);
    std::memcpy(&b[64 + 3], "f.txt", 6);
    std::memcpy(&b[64 + 9], "g.bin", 6);
    std::memcpy(&b[80], "hello", 5);
    b[85] = 1; b[86] = 2; b[87] = 3; b[88] = 4;
    return b;
}

void TestU8() {
    std::vector<uint8_t> file = BuildU8();
    U8Archive arc;
    CHECK(arc.Open(file.data(), file.size()));
    CHECK(arc.entries.size() == 3);
    CHECK(arc.entries[0].isDir && arc.entries[0].path == "a");
    std::vector<uint8_t> out;
    CHECK(arc.ReadFile("a/f.txt", out) && out.size() == 5 && std::memcmp(out.data(), "hello", 5) == 0);
    CHECK(arc.ReadFile("/g.bin", out) && out.size() == 4 && out[0] == 1 && out[3] == 4);
    CHECK(!arc.ReadFile("missing", out));
    std::printf("ok: U8/ARC\n");
}

void Align4(std::vector<uint8_t>& b) {
    while (b.size() % 4) b.push_back(0);
}

void TestTplBrres() {
    // --- TPL con 2 texture (RGBA8 con palette, CI8 con palette) ---
    std::vector<uint8_t> b;
    b.resize(12 + 16); // header + tabella descrittori (2 entry)
    Put32(b, 0, 0x0020AF30u);
    Put32(b, 4, 2);
    auto appendZeros = [&](size_t n) -> uint32_t {
        uint32_t off = (uint32_t)b.size();
        b.resize(b.size() + n, 0);
        return off;
    };
    auto writeImgDesc = [&](uint16_t h, uint16_t w, uint32_t fmt) -> uint32_t {
        Align4(b);
        uint32_t off = (uint32_t)b.size();
        b.resize(b.size() + 0x24, 0);
        Put16(b, off + 0, h);
        Put16(b, off + 2, w);
        Put32(b, off + 4, fmt);
        Put32(b, off + 12, 1); // wrapS
        Put32(b, off + 16, 1); // wrapT
        Put32(b, off + 20, 1); // minFilter
        Put32(b, off + 24, 1); // magFilter
        return off;
    };
    auto writePalDesc = [&](uint16_t items, uint32_t fmt) -> uint32_t {
        Align4(b);
        uint32_t off = (uint32_t)b.size();
        b.resize(b.size() + 12, 0);
        Put16(b, off + 0, items);
        Put32(b, off + 4, fmt);
        return off;
    };
    uint32_t img0 = writeImgDesc(16, 32, 6);   // RGBA8 32x16
    uint32_t pal0 = writePalDesc(16, 5);
    uint32_t img1 = writeImgDesc(16, 16, 9);   // CI8 16x16
    uint32_t pal1 = writePalDesc(16, 5);
    Align4(b);
    uint32_t data0 = appendZeros(2048);
    uint32_t pdata0 = appendZeros(32);
    uint32_t data1 = appendZeros(320);
    uint32_t pdata1 = appendZeros(32);
    Put32(b, img0 + 8, data0);
    Put32(b, pal0 + 8, pdata0);
    Put32(b, img1 + 8, data1);
    Put32(b, pal1 + 8, pdata1);
    Put32(b, 12, img0); Put32(b, 16, pal0);
    Put32(b, 20, img1); Put32(b, 24, pal1);

    TplFile tpl;
    CHECK(tpl.Open(b.data(), b.size()));
    CHECK(tpl.textures.size() == 2);
    const TplTexture& t0 = tpl.textures[0];
    CHECK(t0.width == 32 && t0.height == 16 && t0.format == 6 && t0.imageSize == 2048);
    CHECK(t0.hasPalette && t0.paletteItems == 16 && t0.paletteSize == 32 && t0.dataOffset == data0);
    const TplTexture& t1 = tpl.textures[1];
    CHECK(t1.format == 9 && t1.width == 16 && t1.imageSize == 320 && t1.dataOffset == data1);
    std::printf("ok: TPL\n");

    // --- BRRES minimale: FLEN + MDAT(TEX0) ---
    std::vector<uint8_t> r(0x20, 0);
    std::memcpy(&r[0], "BRES", 4);
    Put16(r, 4, 0xFEFF);
    Put16(r, 6, 0x0100);
    Put32(r, 12, 0x20);
    auto addChunk = [&](const char* magic, const std::vector<uint8_t>& payload) {
        uint32_t size = 12 + (uint32_t)payload.size();
        size_t off = r.size();
        r.resize(r.size() + 12, 0);
        std::memcpy(&r[off], magic, 4);
        Put32(r, off + 4, size);
        r.insert(r.end(), payload.begin(), payload.end());
        Align4(r);
    };
    addChunk("FLEN", {'t', 'e', 's', 't', 0, 0, 0, 0});
    {
        std::vector<uint8_t> tex(16, 0xAB);
        std::vector<uint8_t> mdatPayload;
        mdatPayload.resize(12, 0);
        std::memcpy(&mdatPayload[0], "TEX0", 4);
        Put32(mdatPayload, 4, 12 + 16);
        mdatPayload.insert(mdatPayload.end(), tex.begin(), tex.end());
        addChunk("MDAT", mdatPayload);
    }
    Put32(r, 8, (uint32_t)r.size());

    BrresFile brres;
    CHECK(brres.Open(r.data(), r.size()));
    CHECK(brres.chunks.size() == 2 && brres.chunks[0].magic == "FLEN" && brres.chunks[1].magic == "MDAT");
    CHECK(brres.FindChunk("MDAT") != nullptr && brres.FindChunk("LYT0") == nullptr);
    std::vector<BrresChunk> subs;
    CHECK(brres.ListMdatSubChunks(r.data(), r.size(), subs));
    CHECK(subs.size() == 1 && subs[0].magic == "TEX0" && subs[0].size == 28);
    std::printf("ok: BRRES\n");
}

} // namespace

int main() {
    TestRso();
    TestU8();
    TestTplBrres();
    std::printf("ALL ASSET FORMAT TESTS PASSED\n");
    return 0;
}
