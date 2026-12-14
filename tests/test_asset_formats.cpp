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
#include "brres_parser.hpp"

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

    // --- BRRES reale: header 0x10, ROOT/cartelle, FLEN, MDAT(TEX0), MDL0 ---
    std::vector<uint8_t> r;
    auto growTo = [&](size_t n) { if (r.size() < n) r.resize(n, 0); };
    auto align32To = [&]() { while (r.size() % 32) r.push_back(0); };
    auto putStr = [&](const char* s) -> uint32_t {
        uint32_t lenOff = (uint32_t)r.size();
        r.resize(r.size() + 4, 0);
        Put32(r, lenOff, (uint32_t)std::strlen(s));
        uint32_t chars = (uint32_t)r.size();
        r.insert(r.end(), s, s + std::strlen(s) + 1);
        Align4(r);
        return chars;
    };
    auto putF32 = [&](std::vector<uint8_t>& buf, size_t off, float f) {
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        Put32(buf, off, bits);
    };
    growTo(0x10);
    const uint32_t rootOff = 0x10;
    const uint32_t masterOff = rootOff + 8;
    const uint32_t texGroupOff = masterOff + 8 + 16 + 2 * 16;
    const uint32_t mdlGroupOff = texGroupOff + 8 + 16 + 16;
    growTo(mdlGroupOff + 8 + 16 + 16);
    uint32_t folderTexStr = putStr("Textures(NW4R)");
    uint32_t folderMdlStr = putStr("3DModels(NW4R)");
    uint32_t texNameStr = putStr("test.tex");
    uint32_t mdlNameStr = putStr("test.mdl");
    align32To();
    const uint32_t flenOff = (uint32_t)r.size();
    const uint32_t mdatOff = flenOff + 32;
    const uint32_t texOff = mdatOff + 16;
    const uint32_t mdlOff = mdatOff + ((2128 + 31) & ~31u);
    // ROOT + gruppi
    std::memcpy(&r[rootOff], "root", 4);
    Put32(r, rootOff + 4, flenOff - rootOff);
    Put32(r, masterOff + 0, 24 + 2 * 16);
    Put32(r, masterOff + 4, 2);
    Put16(r, masterOff + 8, 0xFFFF);
    Put32(r, masterOff + 0x18 + 8, folderTexStr - masterOff);
    Put32(r, masterOff + 0x18 + 12, texGroupOff - masterOff);
    Put32(r, masterOff + 0x28 + 8, folderMdlStr - masterOff);
    Put32(r, masterOff + 0x28 + 12, mdlGroupOff - masterOff);
    Put32(r, texGroupOff + 0, 24 + 16);
    Put32(r, texGroupOff + 4, 1);
    Put16(r, texGroupOff + 8, 0xFFFF);
    Put32(r, texGroupOff + 0x18 + 8, texNameStr - texGroupOff);
    Put32(r, texGroupOff + 0x18 + 12, texOff - texGroupOff);
    Put32(r, mdlGroupOff + 0, 24 + 16);
    Put32(r, mdlGroupOff + 4, 1);
    Put16(r, mdlGroupOff + 8, 0xFFFF);
    Put32(r, mdlGroupOff + 0x18 + 8, mdlNameStr - mdlGroupOff);
    Put32(r, mdlGroupOff + 0x18 + 12, mdlOff - mdlGroupOff);
    // FLEN
    growTo(flenOff + 32);
    std::memcpy(&r[flenOff], "FLEN", 4);
    Put32(r, flenOff + 4, 32);
    Put32(r, flenOff + 12, (uint32_t)(-(int32_t)flenOff));
    std::memcpy(&r[flenOff + 16], "synthetic.brres", 16);
    // MDAT + TEX0 (v3)
    growTo(texOff + 0x40 + 2048);
    std::memcpy(&r[mdatOff], "MDAT", 4);
    Put32(r, mdatOff + 4, 2128);
    Put32(r, mdatOff + 8, 0);
    Put32(r, mdatOff + 12, (uint32_t)(-(int32_t)mdatOff));
    std::memcpy(&r[texOff], "TEX0", 4);
    Put32(r, texOff + 4, 2112);
    Put32(r, texOff + 8, 3);
    Put32(r, texOff + 12, (uint32_t)(-(int32_t)texOff));
    Put32(r, texOff + 0x10, 0x40);
    Put32(r, texOff + 0x14, texNameStr - texOff);
    Put32(r, texOff + 0x18, 0);
    Put16(r, texOff + 0x1C, 32);
    Put16(r, texOff + 0x1E, 16);
    Put32(r, texOff + 0x20, 6);
    Put32(r, texOff + 0x24, 1);
    for (int i = 0; i < 2048; ++i) r[texOff + 0x40 + i] = (uint8_t)(i & 0xFF);
    // MDL0 v11 minimo (chunk separato, poi inserito)
    std::vector<uint8_t> m(0x880, 0);
    std::memcpy(&m[0], "MDL0", 4);
    Put32(m, 4, 0x880);
    Put32(m, 8, 11);
    Put32(m, 12, (uint32_t)(-(int32_t)mdlOff));
    Put32(m, 0x10 + 1 * 4, 0x90);   // bones group
    Put32(m, 0x10 + 2 * 4, 0x1C0);  // positions group
    Put32(m, 0x10 + 8 * 4, 0x280);  // materials group
    Put32(m, 0x10 + 10 * 4, 0x780); // objects group
    Put32(m, 0x48, 0x86C);          // stringOffset (nome modello pooled, len a 0x868)
    Put32(m, 0x868, 7);
    std::memcpy(&m[0x86C], "testmdl", 7);
    // props @0x4C
    Put32(m, 0x4C, 0x40);
    Put32(m, 0x50, (uint32_t)-0x4C);
    Put32(m, 0x5C, 3); Put32(m, 0x60, 1); Put32(m, 0x68, 1); // numVerts@+0x10, numFaces@+0x14, numNodes@+0x1C
    m[0x6E] = 1; // enableExtents (props+0x22)
    Put32(m, 0x70, 0x40); // boneTableOffset relativo a props
    putF32(m, 0x74, -1.0f); putF32(m, 0x78, -1.0f); putF32(m, 0x7C, -1.0f);
    putF32(m, 0x80, 1.0f); putF32(m, 0x84, 1.0f); putF32(m, 0x88, 1.0f);
    // bone group @0x90
    Put32(m, 0x90, 40); Put32(m, 0x94, 1); Put16(m, 0x98, 0xFFFF);
    Put32(m, 0xC8, 5); std::memcpy(&m[0xCC], "bone0", 6);
    Put32(m, 0x90 + 0x18 + 8, 0xCC - 0x90);
    Put32(m, 0x90 + 0x18 + 12, 0xE0 - 0x90);
    // bone data @0xE0
    Put32(m, 0xE0, 0xD0); Put32(m, 0xE4, (uint32_t)-0xE0);
    putF32(m, 0xE0 + 0x20, 1.0f); putF32(m, 0xE0 + 0x24, 1.0f); putF32(m, 0xE0 + 0x28, 1.0f);
    putF32(m, 0xE0 + 0x38, 1.0f); putF32(m, 0xE0 + 0x3C, 2.0f); putF32(m, 0xE0 + 0x40, 3.0f);
    putF32(m, 0xE0 + 0x44, -1.0f); putF32(m, 0xE0 + 0x48, -1.0f); putF32(m, 0xE0 + 0x4C, -1.0f);
    putF32(m, 0xE0 + 0x50, 1.0f); putF32(m, 0xE0 + 0x54, 1.0f); putF32(m, 0xE0 + 0x58, 1.0f);
    // positions group @0x1C0, vertex array @0x200
    Put32(m, 0x1C0, 40); Put32(m, 0x1C4, 1); Put16(m, 0x1C8, 0xFFFF);
    Put32(m, 0x1E8, 4); std::memcpy(&m[0x1EC], "pos0", 5);
    Put32(m, 0x1C0 + 0x18 + 8, 0x1EC - 0x1C0);
    Put32(m, 0x1C0 + 0x18 + 12, 0x200 - 0x1C0);
    Put32(m, 0x200, 0x64); Put32(m, 0x204, (uint32_t)-0x200);
    Put32(m, 0x208, 0x40); Put32(m, 0x200 + 0x14, 1); Put32(m, 0x200 + 0x18, 4);
    m[0x200 + 0x1C] = 0; m[0x200 + 0x1D] = 12; Put16(m, 0x200 + 0x1E, 3);
    // materials group @0x280, material @0x300 con 1 layer
    Put32(m, 0x280, 40); Put32(m, 0x284, 1); Put16(m, 0x288, 0xFFFF);
    Put32(m, 0x2B8, 4); std::memcpy(&m[0x2BC], "mat0", 5);
    Put32(m, 0x280 + 0x18 + 8, 0x2BC - 0x280);
    Put32(m, 0x280 + 0x18 + 12, 0x300 - 0x280);
    Put32(m, 0x300, 0x44C); Put32(m, 0x304, (uint32_t)-0x300);
    Put32(m, 0x300 + 0x18, 2);
    Put32(m, 0x300 + 0x2C, 1);
    Put32(m, 0x300 + 0x30, 0x418);
    Put32(m, 0x300 + 0x418 + 0x18, 1);
    Put32(m, 0x300 + 0x418 + 0x1C, 1);
    Put32(m, 0x300 + 0x418 + 0x20, 5);
    Put32(m, 0x300 + 0x418 + 0x24, 1);
    // objects group @0x780, object @0x800
    Put32(m, 0x780, 40); Put32(m, 0x784, 1); Put16(m, 0x788, 0xFFFF);
    Put32(m, 0x7B8, 4); std::memcpy(&m[0x7BC], "obj0", 5);
    Put32(m, 0x780 + 0x18 + 8, 0x7BC - 0x780);
    Put32(m, 0x780 + 0x18 + 12, 0x800 - 0x780);
    Put32(m, 0x800, 0x68); Put32(m, 0x804, (uint32_t)-0x800);
    Put32(m, 0x800 + 0x18, 0xE0); Put32(m, 0x800 + 0x20, 0x48);
    Put32(m, 0x800 + 0x24, 36); Put32(m, 0x800 + 0x28, 0xB8);
    Put32(m, 0x800 + 0x40, 3); Put32(m, 0x800 + 0x44, 1);
    Put16(m, 0x800 + 0x48, 0); Put16(m, 0x800 + 0x4A, 0);
    growTo(mdlOff);
    r.insert(r.end(), m.begin(), m.end());
    std::memcpy(&r[0], "BRES", 4);
    Put16(r, 4, 0xFEFF);
    Put16(r, 6, 0);
    Put32(r, 8, (uint32_t)r.size());
    Put16(r, 12, (uint16_t)rootOff);
    Put16(r, 14, 3);

    BrresFile brres;
    CHECK(brres.Open(r.data(), r.size()));
    CHECK(brres.FindChunk("MDAT") != nullptr && brres.FindChunk("FLEN") != nullptr);
    CHECK(brres.resources.size() == 2);
    const BrresResource* texRes = brres.FindResource("test.tex");
    const BrresResource* mdlRes = brres.FindResource("test.mdl");
    CHECK(texRes && texRes->folder == "Textures(NW4R)" && texRes->magic == "TEX0" && texRes->version == 3);
    CHECK(mdlRes && mdlRes->folder == "3DModels(NW4R)" && mdlRes->magic == "MDL0" && mdlRes->version == 11);
    std::vector<BrresChunk> subs;
    CHECK(brres.ListMdatSubChunks(r.data(), r.size(), subs));
    CHECK(subs.size() == 1 && subs[0].magic == "TEX0" && subs[0].size == 2112);

    Tex0File tex0;
    CHECK(texRes && tex0.ParseAt(r.data(), r.size(), texRes->offset));
    CHECK(tex0.info.name == "test.tex" && tex0.info.width == 32 && tex0.info.height == 16);
    CHECK(tex0.info.format == 6 && tex0.info.numMipmaps == 1 && tex0.info.dataSize == 2048);

    Mdl0File mdl0;
    CHECK(mdlRes && mdl0.ParseAt(r.data(), r.size(), mdlRes->offset));
    CHECK(mdl0.name == "testmdl");
    CHECK(mdl0.numVertices == 3 && mdl0.numFaces == 1 && mdl0.numNodes == 1);
    CHECK(mdl0.extentsMin[0] == -1.0f && mdl0.extentsMax[0] == 1.0f);
    CHECK(mdl0.bones.size() == 1 && mdl0.bones[0].name == "bone0");
    CHECK(mdl0.bones[0].translation[0] == 1.0f && mdl0.bones[0].translation[2] == 3.0f);
    CHECK(mdl0.bones[0].scale[0] == 1.0f && mdl0.bones[0].bboxMin[1] == -1.0f);
    CHECK(mdl0.positions.size() == 1 && mdl0.positions[0].count == 3 && mdl0.positions[0].format == 4);
    CHECK(mdl0.positions[0].stride == 12 && mdl0.positions[0].name == "pos0");
    CHECK(mdl0.materials.size() == 1 && mdl0.materials[0].layers.size() == 1);
    CHECK(mdl0.materials[0].layers[0].wrapS == 1 && mdl0.materials[0].layers[0].minFilter == 5);
    CHECK(mdl0.objects.size() == 1 && mdl0.objects[0].vertexCount == 3 && mdl0.objects[0].faceCount == 1);
    CHECK(mdl0.objects[0].boneIndex == 0 && mdl0.objects[0].name == "obj0");
    std::printf("ok: BRRES/TEX0/MDL0\n");
}

void TestBrlyt() {
    std::vector<uint8_t> b;
    auto sec = [&](const char* magic, const std::vector<uint8_t>& body) {
        uint32_t off = (uint32_t)b.size();
        b.resize(b.size() + 8, 0);
        std::memcpy(&b[off], magic, 4);
        Put32(b, off + 4, 8 + (uint32_t)body.size());
        b.insert(b.end(), body.begin(), body.end());
        return off;
    };
    auto f32bytes = [](float f) {
        std::vector<uint8_t> v(4);
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        v[0] = (uint8_t)(bits >> 24); v[1] = (uint8_t)(bits >> 16); v[2] = (uint8_t)(bits >> 8); v[3] = (uint8_t)bits;
        return v;
    };
    auto appendF32 = [&](std::vector<uint8_t>& v, float f) {
        auto fb = f32bytes(f);
        v.insert(v.end(), fb.begin(), fb.end());
    };
    b.resize(0x10, 0);
    // lyt1: centered + 640x480
    {
        std::vector<uint8_t> body(12, 0);
        body[0] = 0;
        body.resize(4, 0);
        appendF32(body, 640.0f);
        appendF32(body, 480.0f);
        sec("lyt1", body);
    }
    // txl1: 1 texture "tex.tpl"
    {
        std::vector<uint8_t> body(12, 0); // num+pad+entry(ofs,pad); ofs=8 rel a section+12 -> string a body+20-8... calcolato sotto
        Put16(body, 0, 1);
        // entry a body+4: ofs relativo a (sezione+12) = body+4 -> stringa a body+12: ofs = 12-4 = 8
        Put32(body, 4, 8);
        const char* s = "tex.tpl";
        body.insert(body.end(), s, s + 8);
        sec("txl1", body);
    }
    // mat1: 1 materiale "mat0" completo (header 0x40 + tutti i sottoblocchi bitfield-driven)
    {
        const size_t matSize = 0x40 + 8 + 20 + 4 + 4 + 4 + 4 + 20 + 4 + 32 + 4 + 4;
        std::vector<uint8_t> body(16 + matSize, 0);
        Put16(body, 0, 1);
        Put32(body, 4, 24); // materiale a body+16 => offset rel. sezione (hdr 8) = 24
        uint8_t* m = body.data() + 16;
        std::memcpy(m, "mat0", 4);
        auto put16 = [&](size_t off, uint16_t v) { m[off] = (uint8_t)(v >> 8); m[off + 1] = (uint8_t)v; };
        auto put32 = [&](size_t off, uint32_t v) { Put32(body, 16 + off, v); };
        auto putf = [&](size_t off, float f) {
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            put32(off, bits);
        };
        put16(0x14, 100); put16(0x16, (uint16_t)-200); put16(0x18, 300); put16(0x1A, (uint16_t)-400);
        m[0x2C] = 0x11; m[0x2D] = 0x22; m[0x2E] = 0x33; m[0x2F] = 0x44;
        uint32_t flags = 2u | (1u << 4) | (1u << 8) | (1u << 12) | (1u << 13) | (1u << 15) |
                         (2u << 18) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 27);
        put32(0x3C, flags);
        size_t cur = 0x40;
        // texture maps: {0, wrapS1 wrapT2 min5 mag1}, {1, min7}
        put16(cur, 0); put16(cur + 2, (uint16_t)((1 << 8) | 2 | (5 << 10) | (1 << 2))); cur += 4;
        put16(cur, 1); put16(cur + 2, (uint16_t)(7 << 10)); cur += 4;
        // texture SRT
        putf(cur, 0.5f); putf(cur + 4, -0.25f); putf(cur + 8, 1.5f); putf(cur + 12, 2.0f); putf(cur + 16, 3.0f); cur += 20;
        // texcoord gen
        m[cur] = 1; m[cur + 1] = 2; m[cur + 2] = 3; cur += 4;
        // channel control
        m[cur] = 1; m[cur + 1] = 0; cur += 4;
        // material color
        m[cur] = 0xDE; m[cur + 1] = 0xAD; m[cur + 2] = 0xBE; m[cur + 3] = 0xEF; cur += 4;
        // tev swap table
        m[cur] = 0x1B; m[cur + 1] = 0xE4; m[cur + 2] = 0x00; m[cur + 3] = 0xFF; cur += 4;
        // indirect SRT
        putf(cur, 1.0f); putf(cur + 4, 1.0f); putf(cur + 8, 0.0f); putf(cur + 12, 1.0f); putf(cur + 16, 1.0f); cur += 20;
        // indirect stage
        m[cur] = 0; m[cur + 1] = 1; m[cur + 2] = 2; m[cur + 3] = 3; cur += 4;
        // tev stages x2
        for (int i = 0; i < 16; ++i) m[cur + i] = (uint8_t)(0xA0 + i);
        cur += 16;
        for (int i = 0; i < 16; ++i) m[cur + i] = (uint8_t)(0xB0 + i);
        cur += 16;
        // alpha compare: cond0=6 cond1=7 op=1 val0=0x10 val1=0xF0
        m[cur] = 0x76; m[cur + 1] = 1; m[cur + 2] = 0x10; m[cur + 3] = 0xF0; cur += 4;
        // blend mode
        m[cur] = 1; m[cur + 1] = 4; m[cur + 2] = 5; m[cur + 3] = 0; cur += 4;
        sec("mat1", body);
    }
    auto paneBody = [&](const char* name, float tx, float ty, float w, float h) {
        std::vector<uint8_t> body(0x44, 0);
        body[0] = 0x01; // visible
        body[2] = 0xFF; // alpha
        std::memcpy(&body[4], name, std::strlen(name));
        auto putf = [&](size_t off, float f) {
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            body[off + 0] = (uint8_t)(bits >> 24); body[off + 1] = (uint8_t)(bits >> 16);
            body[off + 2] = (uint8_t)(bits >> 8); body[off + 3] = (uint8_t)bits;
        };
        putf(0x1C, tx); putf(0x20, ty); putf(0x24, 0);
        putf(0x34, 1.0f); putf(0x38, 1.0f);
        putf(0x3C, w); putf(0x40, h);
        return body;
    };
    sec("pan1", paneBody("RootPane", 0, 0, 0, 0));
    sec("pas1", {});
    {
        auto body = paneBody("ChildPic", 10, 20, 100, 50);
        body.resize(0x6C, 0); // base (0x44) + content a 0x44: colori16 + matId@0x54 + numUV@0x56
        Put16(body, 0x54, 0); // materialId (rel sezione 0x5C = body 0x54)
        body[0x56] = 1;       // num UV sets
        sec("pic1", body);
    }
    sec("pae1", {});
    {
        std::vector<uint8_t> body(16 + 2 + 2 + 16, 0);
        std::memcpy(&body[0], "grp0", 4);
        Put16(body, 16, 1);
        std::memcpy(&body[20], "ChildPic", 8);
        sec("grp1", body);
    }
    std::memcpy(&b[0], "RLYT", 4);
    Put16(b, 4, 0xFEFF);
    Put16(b, 6, 10);
    Put32(b, 8, (uint32_t)b.size());
    Put16(b, 12, 0x10);
    Put16(b, 14, 8);

    BrlytFile lyt;
    CHECK(lyt.Open(b.data(), b.size()));
    CHECK(lyt.layoutWidth == 640.0f && lyt.layoutHeight == 480.0f);
    CHECK(lyt.textures.size() == 1 && lyt.textures[0] == "tex.tpl");
    CHECK(lyt.materialNames.size() == 1 && lyt.materialNames[0] == "mat0");
    CHECK(lyt.materials.size() == 1);
    const BrlytMaterial& lmat = lyt.materials[0];
    CHECK(lmat.foreColor[1] == -200 && lmat.tevColor[0][1] == 0x22);
    CHECK(lmat.textureMaps.size() == 2 && lmat.textureMaps[0].wrapS == 1 && lmat.textureMaps[0].wrapT == 2 &&
          lmat.textureMaps[0].minFilter == 5 && lmat.textureMaps[0].magFilter == 1);
    CHECK(lmat.textureMaps[1].textureId == 1 && lmat.textureMaps[1].minFilter == 7);
    CHECK(lmat.textureSRTs.size() == 1 && lmat.textureSRTs[0].tx == 0.5f && lmat.textureSRTs[0].rotation == 1.5f &&
          lmat.textureSRTs[0].sy == 3.0f);
    CHECK(lmat.texCoordGens.size() == 1 && lmat.texCoordGens[0].type == 1 && lmat.texCoordGens[0].matrixSource == 3);
    CHECK(lmat.hasChannelControl && lmat.chanColorSrc == 1 && lmat.chanAlphaSrc == 0);
    CHECK(lmat.hasMaterialColor && lmat.materialColor[0] == 0xDE && lmat.materialColor[3] == 0xEF);
    CHECK(lmat.hasSwapTable && lmat.swapTable[0] == 0x1B && lmat.swapTable[1] == 0xE4);
    CHECK(lmat.indirectSRTs.size() == 1 && lmat.indirectSRTs[0].sx == 1.0f);
    CHECK(lmat.indirectStages.size() == 1 && lmat.indirectStages[0].textureId == 1 && lmat.indirectStages[0].scaleS == 2);
    CHECK(lmat.tevStages.size() == 2 && lmat.tevStages[1][0] == 0xB0);
    CHECK(lmat.hasAlphaCompare && lmat.alphaCond0 == 6 && lmat.alphaCond1 == 7 && lmat.alphaOp == 1 && lmat.alphaVal1 == 0xF0);
    CHECK(lmat.hasBlendMode && lmat.blend[0] == 1 && lmat.blend[2] == 5);
    CHECK(lyt.panes.size() == 2);
    CHECK(lyt.panes[0].name == "RootPane" && lyt.panes[0].type == "pan1" && lyt.panes[0].parent == -1);
    CHECK(lyt.panes[1].name == "ChildPic" && lyt.panes[1].type == "pic1" && lyt.panes[1].parent == 0);
    CHECK(lyt.panes[1].width == 100.0f && lyt.panes[1].translate[1] == 20.0f);
    CHECK(lyt.panes[1].hasMaterial && lyt.panes[1].materialId == 0);
    CHECK(lyt.groups.size() == 1 && lyt.groups[0].name == "grp0" && lyt.groups[0].paneNames[0] == "ChildPic");
    std::printf("ok: BRLYT\n");
}

void TestAnimChunks() {
    auto putF32 = [](std::vector<uint8_t>& buf, size_t off, float f) {
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        Put32(buf, off, bits);
    };
    auto groupHeader = [&](std::vector<uint8_t>& buf, size_t groupOff, uint32_t numEntries) {
        Put32(buf, groupOff + 0, 24 + numEntries * 16);
        Put32(buf, groupOff + 4, numEntries);
        Put16(buf, groupOff + 8, 0xFFFF); // sentinel id
    };
    auto putPooled = [&](std::vector<uint8_t>& buf, size_t lenOff, const char* s) {
        Put32(buf, lenOff, (uint32_t)std::strlen(s));
        std::memcpy(&buf[lenOff + 4], s, std::strlen(s) + 1);
    };

    // ---------- CHR0 v5 ----------
    {
        std::vector<uint8_t> b(0x140, 0);
        std::memcpy(&b[0], "CHR0", 4);
        Put32(b, 4, 0x140);
        Put32(b, 8, 5);
        Put32(b, 0x10, 0x30);          // dataOffset (gruppo)
        Put32(b, 0x18, 0x12C);         // stringOffset (pooled a 0x128)
        Put32(b, 0x128, 3);
        std::memcpy(&b[0x12C], "chr", 4);
        Put16(b, 0x20, 10);            // numFrames
        Put16(b, 0x22, 1);             // numEntries
        Put32(b, 0x24, 1);             // loop
        groupHeader(b, 0x30, 1);
        putPooled(b, 0x58, "bone0");
        Put32(b, 0x30 + 0x18 + 8, 0x5C - 0x30);  // entry nameOff (chars a 0x5C)
        Put32(b, 0x30 + 0x18 + 12, 0x68 - 0x30); // entry dataOff
        // entry @0x68
        uint32_t code = 1u | (1u << 4) | (1u << 15) | (1u << 16) |
                        (1u << 22) | (1u << 23) | (1u << 24) | (2u << 27) | (3u << 30);
        Put32(b, 0x68 + 4, code);
        putF32(b, 0x70, 2.5f);         // scale iso fisso
        putF32(b, 0x74, 0.5f);         // rot X fisso
        Put32(b, 0x78, 0x90 - 0x68);   // rotY -> track I6 @0x90 (offset rel. all'entry)
        Put32(b, 0x7C, 0xB0 - 0x68);   // rotZ -> track I12 @0xB0
        Put32(b, 0x80, 0xD0 - 0x68);   // transX -> track @0xD0
        Put32(b, 0x84, 0xF0 - 0x68);   // transY -> track @0xF0
        Put32(b, 0x88, 0x110 - 0x68);  // transZ -> track @0x110
        // rotY I6 @0x90
        Put16(b, 0x90, 2); putF32(b, 0x94, 1.0f); putF32(b, 0x98, 0.5f); putF32(b, 0x9C, 1.0f);
        Put16(b, 0xA0, (uint16_t)(5 << 5)); Put16(b, 0xA2, 4); Put16(b, 0xA4, 0);
        Put16(b, 0xA6, (uint16_t)(10 << 5)); Put16(b, 0xA8, 8); Put16(b, 0xAA, 0);
        // rotZ I12 @0xB0
        Put16(b, 0xB0, 1); putF32(b, 0xB4, 1.0f);
        putF32(b, 0xB8, 2.0f); putF32(b, 0xBC, 9.0f); putF32(b, 0xC0, 0.0f);
        // trans tracks I12
        const struct { uint32_t off; float frame; float value; } trs[] = {{0xD0, 0, 7}, {0xF0, 1, 8}, {0x110, 2, 9}};
        for (auto& tr : trs) {
            Put16(b, tr.off, 1); putF32(b, tr.off + 4, 1.0f);
            putF32(b, tr.off + 8, tr.frame); putF32(b, tr.off + 12, tr.value); putF32(b, tr.off + 16, 0.0f);
        }
        Chr0File chr;
        CHECK(chr.ParseAt(b.data(), b.size(), 0));
        CHECK(chr.numFrames == 10 && chr.loop == 1 && chr.name == "chr");
        CHECK(chr.bones.size() == 1 && chr.bones[0].name == "bone0" && chr.bones[0].code == code);
        CHECK(chr.bones[0].scale[0].isFixed && chr.bones[0].scale[0].fixedValue == 2.5f);
        CHECK(chr.bones[0].rot[0].isFixed && chr.bones[0].rot[0].fixedValue == 0.5f);
        CHECK(chr.bones[0].rot[1].track.format == 2);
        CHECK(chr.bones[0].rot[1].track.keyValues.size() == 2 &&
              chr.bones[0].rot[1].track.keyValues[0] == 3.0f && chr.bones[0].rot[1].track.keyValues[1] == 5.0f);
        CHECK(chr.bones[0].rot[1].track.keyFrames[1] == 10.0f);
        CHECK(chr.bones[0].rot[2].track.keyValues.size() == 1 && chr.bones[0].rot[2].track.keyValues[0] == 9.0f);
        CHECK(chr.bones[0].trans[0].track.keyValues[0] == 7.0f && chr.bones[0].trans[2].track.keyValues[0] == 9.0f);
        std::printf("ok: CHR0\n");
    }

    // ---------- CLR0 v4 ----------
    {
        std::vector<uint8_t> b(0xC0, 0);
        std::memcpy(&b[0], "CLR0", 4);
        Put32(b, 4, 0xC0);
        Put32(b, 8, 4);
        Put32(b, 0x10, 0x28); // dataOffset
        Put16(b, 0x20, 3);    // frames
        Put16(b, 0x22, 1);    // entries
        groupHeader(b, 0x28, 1);
        putPooled(b, 0x50, "mat0");
        Put32(b, 0x28 + 0x18 + 8, 0x54 - 0x28);
        Put32(b, 0x28 + 0x18 + 12, 0x60 - 0x28);
        Put32(b, 0x60 + 4, 0xC103); // flags: t0 cost+exists, t4 exists, t7 cost+exists
        Put32(b, 0x68, 0xFFFFFFFFu); Put32(b, 0x6C, 0x11223344u); // t0 record
        Put32(b, 0x70, 0xFF000000u); Put32(b, 0x74, 0x90 - (0x70 + 4)); // t4 record -> array @0x90
        Put32(b, 0x78, 0xFFFFFFFFu); Put32(b, 0x7C, 0x55667788u); // t7 record
        Put32(b, 0x90, 0xA0); Put32(b, 0x94, 0xA1); Put32(b, 0x98, 0xA2); Put32(b, 0x9C, 0xA3);
        Clr0File clr;
        CHECK(clr.ParseAt(b.data(), b.size(), 0));
        CHECK(clr.materials.size() == 1 && clr.materials[0].name == "mat0");
        CHECK(clr.materials[0].targets[0].constant && clr.materials[0].targets[0].color == 0x11223344u);
        CHECK(!clr.materials[0].targets[4].constant && clr.materials[0].targets[4].colors.size() == 4);
        CHECK(clr.materials[0].targets[4].colors[0] == 0xA0u && clr.materials[0].targets[4].colors[3] == 0xA3u);
        CHECK(clr.materials[0].targets[7].constant && clr.materials[0].targets[7].color == 0x55667788u);
        CHECK(!clr.materials[0].targets[1].exists);
        std::printf("ok: CLR0\n");
    }

    // ---------- PAT0 v4 ----------
    {
        std::vector<uint8_t> b(0x100, 0);
        std::memcpy(&b[0], "PAT0", 4);
        Put32(b, 4, 0x100);
        Put32(b, 8, 4);
        Put32(b, 0x10, 0xA0); // dataOffset (gruppo)
        Put32(b, 0x14, 0x40); // texTable
        Put32(b, 0x18, 0x60); // pltTable
        Put32(b, 0x1C, 0x80); // texPtrTable
        Put32(b, 0x20, 0x90); // pltPtrTable
        Put16(b, 0x30, 10);   // frames
        Put16(b, 0x32, 1);    // entries
        Put16(b, 0x34, 1);    // numTexPtr
        Put16(b, 0x36, 1);    // numPltPtr
        Put32(b, 0x40, 0x54); // tex name chars @0x54
        putPooled(b, 0x50, "tex.tpl");
        Put32(b, 0x60, 0x74); // plt name chars @0x74
        putPooled(b, 0x70, "pal.plt");
        Put16(b, 0x80, 1); putF32(b, 0x84, 1.0f); // texture table: count + frameScale
        putF32(b, 0x88, 0.0f); Put16(b, 0x8C, 0); Put16(b, 0x8E, 0); // key0
        std::memcpy(&b[0x90], &b[0x80], 16); // plt table identica
        groupHeader(b, 0xA0, 1);
        putPooled(b, 0xE0, "mat0");
        Put32(b, 0xA0 + 0x18 + 8, 0xE4 - 0xA0);
        Put32(b, 0xA0 + 0x18 + 12, 0xC0 - 0xA0);
        Put32(b, 0xC8, 0x80 - 0xC0); // pattern tex table offset (relativo all'entry)
        Pat0File pat;
        CHECK(pat.ParseAt(b.data(), b.size(), 0));
        CHECK(pat.textureNames.size() == 1 && pat.textureNames[0] == "tex.tpl");
        CHECK(pat.paletteNames.size() == 1 && pat.paletteNames[0] == "pal.plt");
        CHECK(pat.entries.size() == 1 && pat.entries[0].name == "mat0");
        CHECK(pat.entries[0].tables.size() == 1 && pat.entries[0].tables[0].keys.size() == 1);
        CHECK(pat.entries[0].tables[0].frameScale == 1.0f);
        std::printf("ok: PAT0\n");
    }

    // ---------- SRT0 v5 ----------
    {
        std::vector<uint8_t> b(0x100, 0);
        std::memcpy(&b[0], "SRT0", 4);
        Put32(b, 4, 0x100);
        Put32(b, 8, 5);
        Put32(b, 0x10, 0x30); // dataOffset
        Put16(b, 0x20, 10);   // frames
        Put16(b, 0x22, 1);    // entries
        Put32(b, 0x28, 1);    // loop (matrixMode@0x24 = 0)
        groupHeader(b, 0x30, 1);
        putPooled(b, 0x6C, "mat0");
        Put32(b, 0x30 + 0x18 + 8, 0x70 - 0x30);
        Put32(b, 0x30 + 0x18 + 12, 0x80 - 0x30);
        Put32(b, 0x84, 5); // textureIndices bits 0,2
        // texture0 @0x8C: code con scaleX/Y fissi, rot track, trans fissi
        Put32(b, 0x8C, 0x361);
        putF32(b, 0x90, 1.5f); putF32(b, 0x94, 2.5f);
        Put32(b, 0x98, 0xB0 - 0x98);
        putF32(b, 0x9C, 3.5f); putF32(b, 0xA0, 4.5f);
        // track I12 @0xB0
        Put16(b, 0xB0, 1); putF32(b, 0xB4, 1.0f); putF32(b, 0xB8, 2.0f); putF32(b, 0xBC, 0.25f); putF32(b, 0xC0, 0.0f);
        // texture2 @0xC4: solo rotazione (noScale bit1, noTrans bit3)
        Put32(b, 0xC4, 0xB);
        Put32(b, 0xC8, 0xE0 - 0xC8);
        Put16(b, 0xE0, 1); putF32(b, 0xE4, 1.0f); putF32(b, 0xE8, 0.0f); putF32(b, 0xEC, 1.0f); putF32(b, 0xF0, 0.0f);
        Srt0File srt;
        CHECK(srt.ParseAt(b.data(), b.size(), 0));
        CHECK(srt.materials.size() == 1 && srt.materials[0].name == "mat0");
        CHECK(srt.materials[0].textures.size() == 2);
        const Srt0TextureAnim& tx0 = srt.materials[0].textures[0];
        CHECK(tx0.channels[0].isFixed && tx0.channels[0].fixedValue == 1.5f);
        CHECK(tx0.channels[1].isFixed && tx0.channels[1].fixedValue == 2.5f);
        CHECK(!tx0.channels[2].isFixed && tx0.channels[2].track.keyValues.size() == 1 &&
              tx0.channels[2].track.keyValues[0] == 0.25f && tx0.channels[2].track.keyFrames[0] == 2.0f);
        CHECK(tx0.channels[3].fixedValue == 3.5f && tx0.channels[4].fixedValue == 4.5f);
        const Srt0TextureAnim& tx1 = srt.materials[0].textures[1];
        CHECK(!tx1.channels[0].present && tx1.channels[2].track.keyValues[0] == 1.0f);
        std::printf("ok: SRT0\n");
    }

    // ---------- SHP0 v4 ----------
    {
        std::vector<uint8_t> b(0x140, 0);
        std::memcpy(&b[0], "SHP0", 4);
        Put32(b, 4, 0x140);
        Put32(b, 8, 4);
        Put32(b, 0x10, 0x40); // dataOffset
        Put32(b, 0x14, 0x30); // stringListOffset
        Put16(b, 0x24, 5);    // frames
        Put16(b, 0x26, 1);    // entries
        Put32(b, 0x30, 0x124); Put32(b, 0x34, 0x134); // string list -> pooled chars
        putPooled(b, 0x120, "shape0");
        putPooled(b, 0x130, "shape1");
        groupHeader(b, 0x40, 1);
        putPooled(b, 0x80, "obj0");
        Put32(b, 0x40 + 0x18 + 8, 0x84 - 0x40);
        Put32(b, 0x40 + 0x18 + 12, 0x90 - 0x40);
        // entry @0x90
        Put16(b, 0x90 + 0x0A, 2);          // numIndices
        Put32(b, 0x90 + 0x0C, 1u << 1);    // fixedFlags: target1 fisso
        Put32(b, 0x90 + 0x10, 0x1C);       // indicesOffset
        Put32(b, 0xA4, 0x100 - 0xA4);      // entryOffset[0] -> keyframe block @0x100
        putF32(b, 0xA8, 7.5f);             // entryOffset[1] fisso
        Put16(b, 0xAC, 0); Put16(b, 0xAE, 1); // indices [0,1]
        Put16(b, 0x100, 2); putF32(b, 0x104, 0.5f);
        putF32(b, 0x108, 1.0f); putF32(b, 0x10C, 2.0f); putF32(b, 0x110, 3.0f);
        putF32(b, 0x114, 4.0f); putF32(b, 0x118, 5.0f); putF32(b, 0x11C, 6.0f);
        Shp0File shp;
        CHECK(shp.ParseAt(b.data(), b.size(), 0));
        CHECK(shp.entries.size() == 1 && shp.entries[0].name == "obj0");
        CHECK(shp.entries[0].targets.size() == 2);
        CHECK(shp.entries[0].targets[0].name == "shape0" && !shp.entries[0].targets[0].isFixed);
        CHECK(shp.entries[0].targets[0].recip == 0.5f && shp.entries[0].targets[0].vertices.size() == 2);
        CHECK(shp.entries[0].targets[0].vertices[1][2] == 6.0f);
        CHECK(shp.entries[0].targets[1].isFixed && shp.entries[0].targets[1].fixedValue == 7.5f);
        CHECK(shp.entries[0].targets[1].name == "shape1");
        std::printf("ok: SHP0\n");
    }

    // ---------- VIS0 v4 ----------
    {
        std::vector<uint8_t> b(0x90, 0);
        std::memcpy(&b[0], "VIS0", 4);
        Put32(b, 4, 0x90);
        Put32(b, 8, 4);
        Put32(b, 0x10, 0x28); // dataOffset
        Put16(b, 0x20, 4);    // frames
        Put16(b, 0x22, 2);    // entries
        Put32(b, 0x24, 1);    // loop
        groupHeader(b, 0x28, 2);
        putPooled(b, 0x68, "node0");
        putPooled(b, 0x78, "node1");
        Put32(b, 0x28 + 0x18 + 8, 0x6C - 0x28);
        Put32(b, 0x28 + 0x18 + 12, 0x70 - 0x28);
        Put32(b, 0x28 + 0x28 + 8, 0x7C - 0x28);
        Put32(b, 0x28 + 0x28 + 12, 0x80 - 0x28);
        Put32(b, 0x70 + 4, 3); // entry0: Enabled|Constant
        Put32(b, 0x80 + 4, 0); // entry1: bitstream
        b[0x88] = 0xB0;        // 10110 -> frameLimit 5: 1,0,1,1,0
        Vis0File vis;
        CHECK(vis.ParseAt(b.data(), b.size(), 0));
        CHECK(vis.entries.size() == 2);
        CHECK(vis.entries[0].name == "node0" && vis.entries[0].constant && vis.entries[0].constVisible);
        CHECK(!vis.entries[1].constant && vis.entries[1].frames.size() == 5);
        CHECK(vis.entries[1].frames[0] == 1 && vis.entries[1].frames[1] == 0 && vis.entries[1].frames[4] == 0);
        std::printf("ok: VIS0\n");
    }

    // ---------- SCN0 v4 ----------
    {
        std::vector<uint8_t> b;
        b.resize(0x44, 0);
        const uint32_t masterOff = 0x44;
        b.resize(masterOff + 8 + 16 + 5 * 16, 0);
        uint32_t subOff[5];
        uint32_t cur = (uint32_t)b.size();
        for (int i = 0; i < 5; ++i) { subOff[i] = cur; cur += 40; }
        b.resize(cur, 0);
        auto putStrLocal = [&](const char* s) -> uint32_t {
            uint32_t lenOff = (uint32_t)b.size();
            b.resize(b.size() + 4, 0);
            Put32(b, lenOff, (uint32_t)std::strlen(s));
            uint32_t chars = (uint32_t)b.size();
            b.insert(b.end(), s, s + std::strlen(s) + 1);
            Align4(b);
            return chars;
        };
        const char* folderNames[5] = {"LightSet(NW4R)", "AmbLights(NW4R)", "Lights(NW4R)", "Fogs(NW4R)", "Cameras(NW4R)"};
        const char* resNames[5] = {"set0", "amb0", "light0", "fog0", "cam0"};
        uint32_t folderStr[5], resStr[5], stubOff[5];
        for (auto& s : folderStr) s = putStrLocal(folderNames[0]); // placeholder sostituito sotto
        folderStr[0] = 0;
        b.resize(0x44 + 8 + 16 + 5 * 16, 0); // ripristina layout gruppi (putStr ha spostato)
        // Ricostruzione pulita: azzera e riscrivi tutto con layout fisso calcolato a priori.
        b.assign(0x44, 0);
        // master group @0x44 (104 byte), sottogruppi 5*40 a seguire, poi stringhe, poi stub.
        // Calcolo offset: gruppi finiscono a 0x44+104+200 = 0x170; stringhe da li'.
        uint32_t strCur = 0x44 + 104 + 200;
        auto strAt = [&](int idx) -> uint32_t {
            // ritorna charsAbs simulando putStrLocal sequenziale senza scrivere (per patch anticipata)
            return strCur + idx * 4 + 0; // placeholder, non usato
        };
        (void)strAt; (void)folderStr; (void)resStr; (void)stubOff;
        // Scrittura diretta con layout calcolato:
        b.resize(strCur, 0);
        auto appendStr = [&](const char* s) -> uint32_t {
            uint32_t lenOff = (uint32_t)b.size();
            b.resize(b.size() + 4, 0);
            Put32(b, lenOff, (uint32_t)std::strlen(s));
            uint32_t chars = (uint32_t)b.size();
            b.insert(b.end(), s, s + std::strlen(s) + 1);
            while (b.size() % 4) b.push_back(0);
            return chars;
        };
        uint32_t fStr[5], rStr[5];
        for (int i = 0; i < 5; ++i) fStr[i] = appendStr(folderNames[i]);
        for (int i = 0; i < 5; ++i) rStr[i] = appendStr(resNames[i]);
        uint32_t stub[5];
        for (int i = 0; i < 5; ++i) { stub[i] = (uint32_t)b.size(); b.resize(b.size() + 0x20, 0); Put32(b, stub[i], 0x20); }
        // header SCN0 v4
        std::memcpy(&b[0], "SCN0", 4);
        Put32(b, 4, (uint32_t)b.size());
        Put32(b, 8, 4);
        Put32(b, 0x10, masterOff);
        Put32(b, 0x14, stub[0]); Put32(b, 0x18, stub[1]); Put32(b, 0x1C, stub[2]);
        Put32(b, 0x20, stub[3]); Put32(b, 0x24, stub[4]);
        Put16(b, 0x30, 30); // frameCount
        Put16(b, 0x32, 1);  // specLightCount
        Put16(b, 0x38, 1); Put16(b, 0x3A, 1); Put16(b, 0x3C, 1); Put16(b, 0x3E, 1); Put16(b, 0x40, 1);
        // master group
        Put32(b, masterOff, 104); Put32(b, masterOff + 4, 5); Put16(b, masterOff + 8, 0xFFFF);
        for (int i = 0; i < 5; ++i) {
            uint32_t e = masterOff + 0x18 + (uint32_t)i * 16;
            Put32(b, e + 8, fStr[i] - masterOff);
            Put32(b, e + 12, subOff[i] - masterOff);
            uint32_t sg = subOff[i];
            Put32(b, sg, 40); Put32(b, sg + 4, 1); Put16(b, sg + 8, 0xFFFF);
            Put32(b, sg + 0x18 + 8, rStr[i] - sg);
            Put32(b, sg + 0x18 + 12, stub[i] - sg);
        }
        Scn0File scn;
        CHECK(scn.ParseAt(b.data(), b.size(), 0));
        CHECK(scn.frameCount == 30 && scn.lightCount == 1 && scn.cameraCount == 1);
        CHECK(scn.folders.size() == 5);
        CHECK(scn.folders[2].name == "Lights(NW4R)" && scn.folders[2].resources.size() == 1 &&
              scn.folders[2].resources[0].first == "light0");
        CHECK(scn.folders[0].resources[0].first == "set0" && scn.folders[4].resources[0].first == "cam0");
        std::printf("ok: SCN0\n");
    }
}
} // namespace

int main() {
    TestRso();
    TestU8();
    TestTplBrres();
    TestBrlyt();
    TestAnimChunks();
    std::printf("ALL ASSET FORMAT TESTS PASSED\n");
    return 0;
}
