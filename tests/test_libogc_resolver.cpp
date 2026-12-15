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

} // namespace

int main() {
    TestCompleteClusterKeepsHle();
    TestIncompleteClusterFallsBackToGuest();
    TestNoClusterLeavesEverythingAlone();
    TestUnrelatedHooksSurvive();
    std::printf("ALL LIBOGC RESOLVER TESTS PASSED\n");
    return 0;
}
