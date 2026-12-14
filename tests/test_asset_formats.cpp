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
    // mat1: 1 materiale "mat0" (struttura 0x40: nome20 + bitfield a +0x3C)
    {
        std::vector<uint8_t> body(12 + 4 + 0x40, 0);
        Put16(body, 0, 1);
        // materiale a body+16 => offset relativo alla sezione (hdr 8) = 24
        Put32(body, 4, 24);
        std::memcpy(&body[16], "mat0", 4);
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
    CHECK(lyt.panes.size() == 2);
    CHECK(lyt.panes[0].name == "RootPane" && lyt.panes[0].type == "pan1" && lyt.panes[0].parent == -1);
    CHECK(lyt.panes[1].name == "ChildPic" && lyt.panes[1].type == "pic1" && lyt.panes[1].parent == 0);
    CHECK(lyt.panes[1].width == 100.0f && lyt.panes[1].translate[1] == 20.0f);
    CHECK(lyt.panes[1].hasMaterial && lyt.panes[1].materialId == 0);
    CHECK(lyt.groups.size() == 1 && lyt.groups[0].name == "grp0" && lyt.groups[0].paneNames[0] == "ChildPic");
    std::printf("ok: BRLYT\n");
}

} // namespace

int main() {
    TestRso();
    TestU8();
    TestTplBrres();
    TestBrlyt();
    std::printf("ALL ASSET FORMAT TESTS PASSED\n");
    return 0;
}
