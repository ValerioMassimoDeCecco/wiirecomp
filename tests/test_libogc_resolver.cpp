// Regression test della coerenza dell'allocatore libc risolto per firma.
// Se anche una sola funzione dell'heap resta nel DOL mentre le altre sono in HLE, un
// puntatore dell'allocatore nativo finirebbe nel newlib del gioco (o viceversa): qui si
// verifica che il cluster sia sempre tutto HLE oppure tutto guest.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "libogc_cluster.hpp"
#include "dol_loader.hpp"
#include "libogc_resolver.hpp"

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

namespace {

const char* kHeapKeys[] = {"malloc", "malloc_r", "free", "free_r", "calloc", "calloc_r", "sbrk_r"};

LibogcResolveResult MakeResult(const std::vector<std::string>& resolved) {
    LibogcResolveResult res;
    uint32_t addr = 0x80030000u;
    for (const auto& key : resolved) {
        res.addr[key] = addr;
        addr += 0x40;
    }
    // Le funzioni non risolte arrivano dal resolving come "missing".
    for (const char* key : kHeapKeys) {
        if (!res.Has(key)) res.missing.emplace_back(key);
    }
    return res;
}

bool HasAll(const LibogcResolveResult& res) {
    for (const char* key : kHeapKeys) {
        if (!res.Has(key)) return false;
    }
    return true;
}

int CountHeap(const LibogcResolveResult& res) {
    int n = 0;
    for (const char* key : kHeapKeys) {
        if (res.Has(key)) ++n;
    }
    return n;
}

// Tutte le funzioni riconosciute: l'HLE dell'heap resta attivo.
void TestCompleteClusterKeepsHle() {
    std::vector<std::string> all(kHeapKeys, kHeapKeys + 7);
    LibogcResolveResult res = MakeResult(all);
    EnforceLibcClusterConsistency(res);
    CHECK(res.libcHeapMode == "hle");
    CHECK(HasAll(res));
    CHECK(CountHeap(res) == 7);
    CHECK(res.libcHeapMissing.empty());
}

// Una sola funzione mancante: si rinuncia all'HLE per tutte, cosi' l'heap resta uno solo.
void TestIncompleteClusterFallsBackToGuest() {
    std::vector<std::string> partial = {"malloc", "malloc_r", "free", "calloc", "calloc_r", "sbrk_r"};
    LibogcResolveResult res = MakeResult(partial);
    EnforceLibcClusterConsistency(res);
    CHECK(res.libcHeapMode == "guest");
    CHECK(CountHeap(res) == 0);                        // nessun hook sull'heap
    CHECK(res.libcHeapMissing.size() == 1);
    CHECK(res.libcHeapMissing[0] == "free_r");
    CHECK(res.optionalImports.count("free_r") == 1);   // spiegato, non "non trovata"
    for (const auto& m : res.missing) CHECK(m != "free_r");
    CHECK(res.optionalImports.at("free_r").find("heap originale") != std::string::npos);
}

// Nessuna funzione dell'heap riconosciuta: il DOL usa il suo allocatore, nulla da segnalare.
void TestNoClusterLeavesEverythingAlone() {
    LibogcResolveResult res = MakeResult({});
    EnforceLibcClusterConsistency(res);
    CHECK(res.libcHeapMode == "guest");
    CHECK(res.libcHeapMissing.empty());
    CHECK(CountHeap(res) == 0);
    CHECK(res.optionalImports.empty());
}

// Le funzioni fuori dal cluster (memalign, printf) non devono essere toccate.
void TestUnrelatedHooksSurvive() {
    LibogcResolveResult res = MakeResult({"malloc", "malloc_r", "free", "free_r", "calloc", "calloc_r", "sbrk_r", "memalign", "printf"});
    const uint32_t memalignAddr = res.Get("memalign");
    const uint32_t printfAddr = res.Get("printf");
    EnforceLibcClusterConsistency(res);
    CHECK(res.libcHeapMode == "hle");
    CHECK(res.Get("memalign") == memalignAddr);
    CHECK(res.Get("printf") == printfAddr);
}

// Varianti inlined di VIDEO_SetNextFramebuffer / VIDEO_WaitVSync (stile cube.dol):
// store TFBL/BFBL con oris 0x1000 e poll beam 0xCC00202C dentro funzioni contenitrici.
// Devono risultare riconosciute e marcate inlined (nessun hook distruttivo sul contenitore).
void TestInlinedVideoVariants() {
    const uint32_t kBase = 0x80004000;
    const uint32_t words[] = {
        // funzione A (contenitore setnextfb): stwu; oris x2; stw; lwz; stw; blr
        0x9421FFE0, 0x654A1000, 0x65291000, 0x91480000, 0x8141015C, 0x912A0000, 0x4E800020,
        // funzione B (contenitore waitvsync): stwu; lis r26,0xCC00; ori r26,0x202C;
        // lhz; clrlwi filler; lhz; bc indietro; blr
        0x9421FFE0, 0x3F40CC00, 0x635A202C, 0xA15A0000, 0x552A043E, 0xA15A0000, 0x4081FFF8, 0x4E800020,
    };
    DolExecutable dol;
    dol.entryPoint = kBase;
    DolSection sec;
    sec.offset = 0x100;
    sec.address = kBase;
    sec.isText = true;
    sec.size = (uint32_t)sizeof(words);
    sec.data.resize(sizeof(words));
    for (size_t i = 0; i < sizeof(words) / 4; ++i) {
        sec.data[i * 4 + 0] = (uint8_t)(words[i] >> 24);
        sec.data[i * 4 + 1] = (uint8_t)(words[i] >> 16);
        sec.data[i * 4 + 2] = (uint8_t)(words[i] >> 8);
        sec.data[i * 4 + 3] = (uint8_t)(words[i]);
    }
    dol.sections.push_back(sec);

    LibogcResolveResult res = ResolveLibogcSymbols(dol);
    CHECK(res.Has("video_setnextfb"));
    CHECK(res.IsInlined("video_setnextfb"));
    CHECK(res.Get("video_setnextfb") == kBase);
    CHECK(res.Has("video_waitvsync"));
    CHECK(res.IsInlined("video_waitvsync"));
    CHECK(res.Get("video_waitvsync") == kBase + 7 * 4);
}

void TestRecursiveMemsetWrapper() {
    const uint32_t words[] = {
        0x2C050000, 0x9421FFF0, 0x93E1000C, 0x7C7F1B78, 0x4182001C,
        0x7C0802A6, 0x5484063E, 0x90010014, 0x4BFFFFE1, 0x80010014,
        0x7C0803A6, 0x7FE3FB78, 0x83E1000C, 0x38210010, 0x4E800020
    };
    DolExecutable dol;
    DolSection sec{};
    sec.address = 0x80004000;
    sec.isText = true;
    sec.size = sizeof(words);
    for (uint32_t word : words) {
        for (int shift = 24; shift >= 0; shift -= 8) sec.data.push_back((uint8_t)(word >> shift));
    }
    dol.sections.push_back(sec);
    CHECK(ResolveLibogcSymbols(dol).Get("memset") == sec.address);
    // A call to another routine must remain guest code.
    dol.sections[0].data[8 * 4 + 3] = 0xE5;
    CHECK(!ResolveLibogcSymbols(dol).Has("memset"));
    // Duplicate matches cannot identify the intended wrapper uniquely.
    dol.sections[0] = sec;
    sec.address += 0x100;
    dol.sections.push_back(sec);
    CHECK(!ResolveLibogcSymbols(dol).Has("memset"));
}

void TestAdjacentWpadGetters() {
    const uint32_t getter[] = {
        0x28030004, 0x41810018, 0x1C630154, 0x3D208027, 0x3929D000,
        0x7D291A14, 0x80690014, 0x4E800020, 0x38600000, 0x4E800020, 0x60000000
    };
    DolExecutable dol;
    DolSection sec{};
    sec.address = 0x80004000;
    sec.isText = true;
    for (int copy = 0; copy < 2; ++copy) {
        for (uint32_t word : getter)
            for (int shift = 24; shift >= 0; shift -= 8) sec.data.push_back((uint8_t)(word >> shift));
    }
    sec.size = (uint32_t)sec.data.size();
    dol.sections.push_back(sec);
    auto res = ResolveLibogcSymbols(dol);
    CHECK(res.Get("wpad_b") == sec.address);
    CHECK(res.Get("wpad_c") == sec.address + sizeof(getter));
}

} // namespace

int main() {
    TestCompleteClusterKeepsHle();
    TestIncompleteClusterFallsBackToGuest();
    TestNoClusterLeavesEverythingAlone();
    TestUnrelatedHooksSurvive();
    TestInlinedVideoVariants();
    TestRecursiveMemsetWrapper();
    TestAdjacentWpadGetters();
    std::printf("ALL LIBOGC RESOLVER TESTS PASSED\n");
    return 0;
}
