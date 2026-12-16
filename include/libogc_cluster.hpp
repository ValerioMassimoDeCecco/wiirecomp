#pragma once
// Esito della risoluzione delle funzioni libogc/newlib e regole di coerenza tra gli hook.
// Nessuna dipendenza dal DOL: cosi' le regole si possono provare senza Windows
// (tests/test_libogc_resolver.cpp).
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace WiiPort {

struct LibogcResolveResult {
    std::map<std::string, uint32_t> addr;     // chiave -> indirizzo trovato nel DOL
    std::vector<std::string> missing;         // firma non trovata
    std::vector<std::string> ambiguous;       // piu' di una corrispondenza (nessun hook, per sicurezza)
    bool sameLayoutAsReference = false;       // tutte le funzioni sono esattamente agli indirizzi di riferimento
    // Allocatore libc: "hle" se tutte le funzioni dell'heap sono state riconosciute,
    // "guest" se il cluster e' stato disattivato e si usa quello originale del DOL.
    std::string libcHeapMode = "guest";
    std::vector<std::string> libcHeapMissing; // chiavi che hanno impedito l'HLE

    bool IsOptionalImport(const std::string& key) const { return optionalImports.count(key) != 0; }
    std::map<std::string, std::string> optionalImports; // chiave -> perche' resta al guest

    bool IsInlined(const std::string& key) const { return inlinedImports.count(key) != 0; }
    // Chiavi riconosciute solo come blocco inlined dentro un'altra funzione (addr punta
    // alla funzione contenente): nessun hook distruttivo, il runtime gestisce via registri VI.
    std::map<std::string, std::string> inlinedImports; // chiave -> descrizione della variante

    bool Has(const std::string& key) const { return addr.count(key) != 0; }
    uint32_t Get(const std::string& key) const { auto it = addr.find(key); return it == addr.end() ? 0 : it->second; }
};

// L'allocatore newlib non si puo' agganciare a meta': se anche una sola funzione del
// cluster venisse emulata in HLE mentre le altre restano nel DOL, si avrebbero due heap
// diversi (un puntatore di malloc liberato da _free_r HLE, o viceversa) con corruzione
// silenziosa. Qui il cluster diventa tutto HLE oppure tutto guest.
inline void EnforceLibcClusterConsistency(LibogcResolveResult& res) {
    // Solo le chiavi che esistono nella tabella delle firme e che possono incrociarsi:
    // una malloc HLE restituisce puntatori nativi, quindi un free rimasto nel guest li
    // passerebbe al newlib del DOL (corruzione). memalign resta fuori dal cluster: se
    // non e' agganciata si limita a perdere memoria, senza incroci.
    static const char* kHeapKeys[] = {
        "malloc", "malloc_r", "free", "free_r", "calloc", "calloc_r", "sbrk_r"
    };
    std::vector<std::string> missing;
    bool anyResolved = false;
    for (const char* key : kHeapKeys) {
        if (res.Has(key)) anyResolved = true;
    }
    if (!anyResolved) {
        // Nessuna funzione dell'heap riconosciuta: il DOL usa il suo allocatore, niente da fare.
        res.libcHeapMode = "guest";
        return;
    }
    for (const char* key : kHeapKeys) {
        if (!res.Has(key)) missing.emplace_back(key);
    }
    if (missing.empty()) {
        res.libcHeapMode = "hle";
        return;
    }
    // Cluster incompleto: si rinuncia all'HLE per tutte, cosi' l'heap resta uno solo.
    for (const char* key : kHeapKeys) res.addr.erase(key);
    res.libcHeapMode = "guest";
    res.libcHeapMissing = missing;
    for (const auto& key : missing) {
        res.optionalImports[key] = "allocatore libc non riconosciuto per intero: uso l'heap originale del DOL";
        res.missing.erase(std::remove(res.missing.begin(), res.missing.end(), key), res.missing.end());
    }
}

} // namespace WiiPort
