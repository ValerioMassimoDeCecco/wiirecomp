#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>
#include "dol_loader.hpp"
#include "ppc_lifter.hpp"
#include "symbol_map_importer.hpp"
#include "iso_fs_reader.hpp"
#include "libogc_resolver.hpp"

static std::string H(uint32_t v) {
    char b[16];
    snprintf(b, sizeof(b), "0x%08X", v);
    return b;
}

// Limite per TU generato: il compilatore tiene in memoria l'albero dell'intero
// TU (front-end/GIMPLE), quindi compilare pochi TU enormi in parallelo esaurisce
// la RAM anche senza LTO. Sopra questa soglia il generatore aggiunge TU.
static constexpr size_t kTargetTuBytes = 1536 * 1024;

// Cerca nelle prime 'maxWords' istruzioni della funzione un "lwz rD, d(r13)" (lettura da SDA).
// Se rt >= 0 richiede che il registro destinazione sia proprio rt. Ritorna true e lo spiazzamento in outOff.
static bool FindR13Load(const WiiPort::DolExecutable& dol, uint32_t funcAddr, uint32_t maxWords, int rt, int32_t& outOff) {
    for (uint32_t i = 0; i < maxWords; ++i) {
        uint32_t w = 0;
        if (!dol.ReadInstruction(funcAddr + i * 4, w)) return false;
        if ((w & 0xFC1F0000) == 0x800D0000) {                 // lwz rD, d(r13)
            int regD = (int)((w >> 21) & 31);
            if (rt < 0 || regD == rt) {
                outOff = (int16_t)(w & 0xFFFF);
                return true;
            }
        }
    }
    return false;
}

int RunWiiRecompiler(int argc, char* argv[]) {
    std::cout << "=========================================================\n";
    std::cout << "    Wii Universal AOT Recompiler (PPC750CL -> C++)\n";
    std::cout << "=========================================================\n";
    std::cout << "[BUILD] wiirecomp commit: " << WiiPort::BuildCommit() << "\n";

    if (argc < 2) {
        std::cout << "Uso: wiirecomp <file.dol|file.wbfs|file.iso> [output.cpp] [--symbols <map_file>] [--split N|auto]\n";
        return 1;
    }

    std::string dolPath = argv[1];
    std::string outputPath = "recompiled_game.cpp";
    std::string symbolMapPath = "";
    int splitCount = 0; // 0 = auto; altrimenti numero minimo di TU generati

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--symbols" && i + 1 < argc) {
            symbolMapPath = argv[++i];
        } else if (arg == "--split" && i + 1 < argc) {
            const std::string value = argv[++i];
            splitCount = value == "auto" ? 0 : (std::max)(1, std::atoi(value.c_str()));
        } else if (arg.rfind("--split=", 0) == 0) {
            const std::string value = arg.substr(8);
            splitCount = value == "auto" ? 0 : (std::max)(1, std::atoi(value.c_str()));
        } else if (arg[0] != '-') {
            outputPath = arg;
        }
    }

    std::cout << "[ARGS] input=" << dolPath << " output=" << outputPath
              << " symbols=" << (symbolMapPath.empty() ? "<nessuno>" : symbolMapPath)
              << " split=" << (splitCount == 0 ? std::string("auto") : std::to_string(splitCount)) << "\n";

    std::cout << "[PHASE 1/5] Caricamento eseguibile DOL...\n";
    WiiPort::DolExecutable dol;
    if (!dol.Load(dolPath)) {
        std::cerr << "Impossibile caricare il file DOL/WBFS/ISO specificato.\n";
        return 1;
    }
    std::cout << "[DOL] Caricato: entry=0x" << std::hex << dol.entryPoint << std::dec
              << " bss=0x" << std::hex << dol.bssAddress << " size=0x" << dol.bssSize << std::dec
              << " sezioni=" << dol.sections.size() << "\n";

    const bool isDiscInput = WiiPort::DiscImageReader::IsDiscImage(dolPath);
    const bool isRetailSdk = dol.ContainsAsciiTag("<< RVL_SDK") || isDiscInput;
    std::cout << "[PHASE 1/5] Analisi input completata: "
              << (isRetailSdk ? "retail RVL_SDK" : "homebrew/libogc") << "\n";

    WiiPort::PPCLifter lifter(dol);

    // Importazione facoltativa della mappa dei simboli (Ghidra / Dolphin / CodeWarrior)
    if (!symbolMapPath.empty()) {
        std::cout << "[PHASE 1/5] Importazione mappa simboli: " << symbolMapPath << "...\n";
        WiiPort::SymbolMapImporter symbols;
        if (symbols.LoadMapFile(symbolMapPath)) {
            for (const auto& [addr, name] : symbols.addressToName) {
                lifter.AddSymbol(addr, name);
            }
            std::cout << "[SYMBOLS] Importati " << symbols.addressToName.size() << " simboli\n";
        }
    }

    std::cout << "[PHASE 2/5] Scoperta funzioni e ricostruzione grafo di controllo...\n";
    std::cout << "[CFG] Analisi delle funzioni e ricostruzione del grafo di controllo in corso...\n";
    lifter.DiscoverAllFunctions();
    std::cout << "[CFG] Scoperta funzioni completata: " << lifter.discoveredFunctions.size() << " funzioni\n";

    // ------------------------------------------------------------------
    // 0. Risoluzione PER FIRMA delle funzioni libogc/newlib da agganciare.
    //    Per giochi retail RVL_SDK evitiamo falsi positivi delle firme libogc.
    // ------------------------------------------------------------------
    WiiPort::LibogcResolveResult libogc;
    if (!isRetailSdk) {
        std::cout << "[PHASE 2/5] Risoluzione firme libogc/newlib...\n";
        libogc = WiiPort::ResolveLibogcSymbols(dol);
        std::cout << "[LIBOGC] Funzioni libogc riconosciute: " << libogc.addr.size() << "/" << WiiPort::kLibogcSignatureCount;
        if (libogc.sameLayoutAsReference) std::cout << " (layout identico al DOL di riferimento)";
        std::cout << "\n";
        for (const auto& k : libogc.missing)   std::cout << "[LIBOGC]   non trovata : " << k << "\n";
        for (const auto& k : libogc.ambiguous) std::cout << "[LIBOGC]   ambigua     : " << k << " (hook non applicato)\n";
        for (const auto& kv : libogc.optionalImports) {
            std::cout << "[LIBOGC]   opzionale   : " << kv.first << " (" << kv.second << ")\n";
        }
        for (const auto& kv : libogc.inlinedImports) {
            std::cout << "[LIBOGC]   inlined     : " << kv.first << " (" << kv.second << ")\n";
        }
        if (libogc.libcHeapMode == "hle") {
            std::cout << "[LIBOGC] allocatore libc: HLE (malloc/free/calloc/sbrk_r agganciate)\n";
        } else if (!libogc.libcHeapMissing.empty()) {
            std::cout << "[LIBOGC] allocatore libc: originale del DOL (cluster incompleto:";
            for (const auto& m : libogc.libcHeapMissing) std::cout << " " << m;
            std::cout << ")\n"
                         "         Nessun hook sull'heap: malloc/free restano quelli del gioco, quindi\n"
                         "         non possono incrociarsi con l'allocatore nativo.\n";
        }
        if (!libogc.Has("video_setnextfb")) {
            std::cout << "[LIBOGC] ATTENZIONE: VIDEO_SetNextFramebuffer non trovata. Il framebuffer potra' essere\n"
                         "         rilevato solo dai registri VI; se lo schermo resta scuro questo DOL usa una\n"
                         "         versione di libogc diversa da quella di riferimento.\n";
        }
        for (const auto& kv : libogc.addr) lifter.discoveredFunctions.insert(kv.second);
        lifter.setjmpAddr  = libogc.Get("setjmp");
        lifter.longjmpAddr = libogc.Get("longjmp");
        if (lifter.setjmpAddr)  std::cout << "[LIBOGC]   setjmp      : " << H(lifter.setjmpAddr) << "\n";
        if (lifter.longjmpAddr) std::cout << "[LIBOGC]   longjmp     : " << H(lifter.longjmpAddr) << "\n";
    } else {
        std::cout << "[RVL_SDK] Rilevato titolo retail Nintendo Wii (RVL_SDK) -> modalita' nativa HW/IOS/Fiber.\n";
    }

    // Funzioni aggiuntive note solo nel layout del DOL di riferimento (non hanno firma propria)
    static const uint32_t kLegacyFunctions[] = {
        0x8001C6B8, 0x8001C6BC, 0x8003A434, 0x8003A42C, 0x8001FBBC, 0x8001FBA4, 0x8003D6BC, 0x8003D30C,
        0x8003D274, 0x8003D560, 0x8003D628, 0x8003D778, 0x80018140, 0x80009038, 0x80028C54, 0x80028EF4,
        0x80029100, 0x80029108, 0x8002911C, 0x8002916C, 0x800174C0, 0x80017544
    };
    const uint32_t kLegacyInitCpp = 0x80004170;
    if (libogc.sameLayoutAsReference) {
        for (uint32_t a : kLegacyFunctions) {
            if (dol.IsCodeAddress(a)) lifter.discoveredFunctions.insert(a);
        }
    }

    // 1. Rilevamento automatico di devkitPPC _start bootstrap
    std::cout << "[PHASE 2/5] Rilevamento entry point, SDA, VSync e arena...\n";
    std::cout << "[ENTRY] Ricerca bootstrap devkitPPC _start...\n";
    uint32_t devkitStartAddr = 0;
    const uint8_t startSig[] = { 0x94, 0x21, 0xFF, 0xF0, 0x7C, 0x08, 0x02, 0xA6, 0x42, 0x9F, 0x00, 0x05, 0x93, 0xC1, 0x00, 0x08 };
    for (const auto& sec : dol.sections) {
        if (!sec.isText || sec.size < sizeof(startSig)) continue;
        for (uint32_t off = 0; off + sizeof(startSig) <= sec.size; off += 4) {
            if (std::memcmp(&sec.data[off], startSig, sizeof(startSig)) == 0) {
                devkitStartAddr = sec.address + off;
                std::cout << "[ENTRY] Rilevato devkitPPC _start bootstrap a " << H(devkitStartAddr) << "\n";
                lifter.discoveredFunctions.insert(devkitStartAddr);
                break;
            }
        }
        if (devkitStartAddr != 0) break;
    }

    uint32_t detectedMain = 0;
    const uint32_t subsysInitAddr = libogc.Get("subsys_init");
    if (devkitStartAddr != 0) {
        for (uint32_t off = devkitStartAddr; off < devkitStartAddr + 0x60; off += 4) {
            uint32_t w = 0;
            if (dol.ReadInstruction(off, w)) {
                if (((w >> 26) & 0x3F) == 18 && (w & 1)) {
                    int32_t li = (w & 0x03FFFFFC);
                    if (li & 0x02000000) li |= 0xFC000000;
                    uint32_t t = (w & 2) ? li : (off + li);
                    if (dol.IsCodeAddress(t) && t != subsysInitAddr) {
                        detectedMain = t;
                        std::cout << "[MAIN] Rilevato main() a " << H(detectedMain) << "\n";
                        lifter.discoveredFunctions.insert(detectedMain);
                        break;
                    }
                }
            }
        }
    }

    // 2. Rilevamento dinamico basi SDA (Small Data Area: r2 e r13)
    std::cout << "[SDA] Ricerca basi SDA (r2/r13)...\n";
    uint32_t detectedR2 = 0;
    uint32_t detectedR13 = 0;
    for (const auto& sec : dol.sections) {
        if (!sec.isText) continue;
        for (uint32_t off = 0; off + 8 <= sec.size; off += 4) {
            uint32_t w1 = ((uint32_t)sec.data[off] << 24) | ((uint32_t)sec.data[off+1] << 16) | ((uint32_t)sec.data[off+2] << 8) | sec.data[off+3];
            uint32_t w2 = ((uint32_t)sec.data[off+4] << 24) | ((uint32_t)sec.data[off+5] << 16) | ((uint32_t)sec.data[off+6] << 8) | sec.data[off+7];
            if ((w1 & 0xFFFF0000) == 0x3C400000) { // lis r2, hi
                if ((w2 & 0xFFFF0000) == 0x60420000) { // ori r2, r2, lo
                    detectedR2 = ((w1 & 0xFFFF) << 16) | (w2 & 0xFFFF);
                } else if ((w2 & 0xFFFF0000) == 0x38420000) { // addi r2, r2, lo
                    detectedR2 = ((w1 & 0xFFFF) << 16) + (int16_t)(w2 & 0xFFFF);
                }
            }
            if ((w1 & 0xFFFF0000) == 0x3DA00000) { // lis r13, hi
                if ((w2 & 0xFFFF0000) == 0x61AD0000) { // ori r13, r13, lo
                    detectedR13 = ((w1 & 0xFFFF) << 16) | (w2 & 0xFFFF);
                } else if ((w2 & 0xFFFF0000) == 0x39AD0000) { // addi r13, r13, lo
                    detectedR13 = ((w1 & 0xFFFF) << 16) + (int16_t)(w2 & 0xFFFF);
                }
            }
        }
    }
    if (detectedR2)  std::cout << "[SDA] Rilevato _SDA2_BASE_ (r2): " << H(detectedR2) << "\n";
    if (detectedR13) std::cout << "[SDA] Rilevato _SDA_BASE_ (r13): " << H(detectedR13) << "\n";

    // 3. VIDEO_WaitVSync: per giochi libogc usa firma/euristica. Sui giochi retail RVL_SDK,
    //    l'interrupt VI reale sveglia OSSleepThread(&retraceQueue) in modo nativo!
    std::cout << "[VIDEO] Ricerca VIDEO_WaitVSync...\n";
    uint32_t waitVSyncAddr = libogc.Get("video_waitvsync");
    const bool waitVSyncInlined = libogc.IsInlined("video_waitvsync");
    if (waitVSyncInlined) waitVSyncAddr = 0; // inlined: il guest polla il registro beam da solo, nessun hook di sostituzione
    int32_t  retraceCountOff = 0;
    if (waitVSyncAddr != 0) {
        if (!FindR13Load(dol, waitVSyncAddr, 32, -1, retraceCountOff)) retraceCountOff = 0;
    } else if (!isRetailSdk) {
        for (const auto& sec : dol.sections) {
            if (!sec.isText || sec.size < 16) continue;
            for (uint32_t off = 0; off + 12 <= sec.size; off += 4) {
                uint32_t w1 = ((uint32_t)sec.data[off] << 24) | ((uint32_t)sec.data[off+1] << 16) | ((uint32_t)sec.data[off+2] << 8) | sec.data[off+3];
                uint32_t w2 = ((uint32_t)sec.data[off+4] << 24) | ((uint32_t)sec.data[off+5] << 16) | ((uint32_t)sec.data[off+6] << 8) | sec.data[off+7];
                uint32_t w3 = ((uint32_t)sec.data[off+8] << 24) | ((uint32_t)sec.data[off+9] << 16) | ((uint32_t)sec.data[off+10] << 8) | sec.data[off+11];
                if ((w1 & 0xFFFF0000) == 0x812D0000 && (w2 & 0xFFFF07FF) == 0x7C090040 &&
                    (w3 & 0xFFFF0003) == 0x41820000 && (w3 & 0x8000) != 0) {
                    uint32_t fOff = off;
                    while (fOff >= 4) {
                        uint32_t prev = ((uint32_t)sec.data[fOff] << 24) | ((uint32_t)sec.data[fOff+1] << 16) | ((uint32_t)sec.data[fOff+2] << 8) | sec.data[fOff+3];
                        if ((prev & 0xFFFF0000) == 0x94210000) {
                            waitVSyncAddr = sec.address + fOff;
                            retraceCountOff = (int16_t)(w1 & 0xFFFF);
                            break;
                        }
                        fOff -= 4;
                    }
                    if (waitVSyncAddr != 0) break;
                }
            }
            if (waitVSyncAddr != 0) break;
        }
    }
    if (waitVSyncAddr != 0) {
        std::cout << "[VIDEO] Rilevata funzione VIDEO_WaitVSync a " << H(waitVSyncAddr) << "\n";
        lifter.discoveredFunctions.insert(waitVSyncAddr);
    } else if (waitVSyncInlined) {
        std::cout << "[VIDEO] VIDEO_WaitVSync inlined nel DOL: il guest attende il beam da solo (registri VI), nessun hook.\n";
    } else {
        std::cout << "[VIDEO] ATTENZIONE: VIDEO_WaitVSync non trovata, il gioco potrebbe bloccarsi in attesa del VSync.\n";
    }

    // 3b. Rilevamento __VIRetraceHandler (gestisce retraceCount, flush shadow VI regs, pre/postRetraceCB come __console_vipostcb)
    std::cout << "[VIDEO] Ricerca __VIRetraceHandler...\n";
    uint32_t viRetraceHandlerAddr = 0;
    for (const auto& sec : dol.sections) {
        if (!sec.isText || sec.size < 128) continue;
        auto readW = [&](uint32_t byteOff) -> uint32_t {
            return ((uint32_t)sec.data[byteOff] << 24) | ((uint32_t)sec.data[byteOff+1] << 16) |
                   ((uint32_t)sec.data[byteOff+2] << 8) | sec.data[byteOff+3];
        };
        for (uint32_t off = 0; off + 160 <= sec.size; off += 4) {
            uint32_t w = readW(off);
            if ((w & 0xFC00FFFF) == 0x60002030 || (w & 0xFC00FFFF) == 0x38002030) {
                bool h34 = false, h38 = false, h3c = false;
                for (uint32_t k = 4; k <= 160 && off + k < sec.size; k += 4) {
                    uint32_t wk = readW(off + k);
                    if ((wk & 0xFC00FFFF) == 0x60002034 || (wk & 0xFC00FFFF) == 0x38002034) h34 = true;
                    if ((wk & 0xFC00FFFF) == 0x60002038 || (wk & 0xFC00FFFF) == 0x38002038) h38 = true;
                    if ((wk & 0xFC00FFFF) == 0x6000203C || (wk & 0xFC00FFFF) == 0x3800203C) h3c = true;
                }
                if (h34 && h38 && h3c) {
                    uint32_t cur = off;
                    while (cur >= 4 && (readW(cur) & 0xFFFF0000) != 0x94210000) cur -= 4;
                    if ((readW(cur) & 0xFFFF0000) == 0x94210000) {
                        if (cur >= 4 && readW(cur - 4) == 0x7C0802A6) cur -= 4;
                        viRetraceHandlerAddr = sec.address + cur;
                        break;
                    }
                }
            }
        }
        if (viRetraceHandlerAddr != 0) break;
    }
    if (viRetraceHandlerAddr != 0) {
        std::cout << "[VIDEO] Rilevato __VIRetraceHandler a " << H(viRetraceHandlerAddr) << "\n";
        lifter.discoveredFunctions.insert(viRetraceHandlerAddr);
    }

    // 4. Offset SDA (rispetto a r13) delle variabili arena di libogc, letti dal codice di
    //    SYS_GetArena1Lo/Hi ("lwz r3, d(r13)"). Servono a impostare l'arena MEM1 corretta.
    int32_t arena1LoOff = 0, arena1HiOff = 0;
    bool haveArenaOffsets = false;
    std::cout << "[SYS] Ricerca offset SDA arena1...\n";
    if (libogc.Has("arena1lo") && libogc.Has("arena1hi")) {
        haveArenaOffsets = FindR13Load(dol, libogc.Get("arena1lo"), 16, 3, arena1LoOff) &&
                           FindR13Load(dol, libogc.Get("arena1hi"), 16, 3, arena1HiOff);
    }
    if (haveArenaOffsets) {
        std::cout << "[SYS] Offset SDA arena1: lo=" << arena1LoOff << " hi=" << arena1HiOff << "\n";
    }

    std::cout << "[CFG] Scoperte " << std::to_string(lifter.discoveredFunctions.size()) << " funzioni uniche.\n";

    std::cout << "[PHASE 3/5] Generazione codice C++ nativo in memoria per " << outputPath << "...\n";
    std::cout << "[LIFTER] Generazione codice C++ nativo su " << outputPath << "...\n";

    // Genera i corpi di tutte le funzioni in memoria: servono per ripartirli in
    // piu' TU compilabili in parallelo su tutti i core (--split N|auto).
    std::vector<std::string> bodies;
    const size_t totalBodies = lifter.discoveredFunctions.size();
    bodies.reserve(totalBodies);
    size_t liftedCount = 0;
    size_t liftedBytes = 0;
    const size_t progressStep = (totalBodies >= 512) ? 256 : (totalBodies > 0 ? totalBodies : 1);
    for (uint32_t addr : lifter.discoveredFunctions) {
        bodies.push_back(lifter.LiftFunction(addr));
        liftedBytes += bodies.back().size();
        ++liftedCount;
        if (liftedCount % progressStep == 0 || liftedCount == totalBodies) {
            std::cout << "[LIFTER] " << liftedCount << "/" << totalBodies << " funzioni generate ("
                      << (liftedBytes / 1024) << " KB di C++)...\n";
        }
    }
    const size_t sizeBasedSplit = std::max<size_t>(
        1, (liftedBytes + kTargetTuBytes - 1) / kTargetTuBytes);
    if (splitCount <= 0) {
        splitCount = (int)sizeBasedSplit;
    } else if (sizeBasedSplit > (size_t)splitCount) {
        std::cout << "[SPLIT] Limite dimensione TU: split " << splitCount << " -> "
                  << sizeBasedSplit << " (" << (liftedBytes / 1024) << " KB di C++ generato)\n";
        splitCount = (int)sizeBasedSplit;
    }
    if (splitCount > 1 && bodies.size() < (size_t)splitCount) splitCount = (int)bodies.size();
    if (splitCount < 1) splitCount = 1;
    std::cout << "[LIFTER] Generazione completata: " << bodies.size() << " funzioni, "
              << bodies.size() << " corpi pronti\n";

    // Diagnostica del lifting: i casi non supportati restano commenti nel C++ generato,
    // quindi vanno riepilogati qui e nell'header (visibili senza analizzare il file).
    const WiiPort::LifterDiagnostics& liftDiag = lifter.diagnostics;
    std::ostringstream liftSummary;
    liftSummary << "istruzioni=" << liftDiag.instructions
                << " non_supportate=" << liftDiag.unsupportedTotal
                << " nop/padding=" << liftDiag.nopPadding
                << " nop/ori=" << liftDiag.nopOri
                << " isync=" << liftDiag.isync
                << " sync/cache/tlb=" << liftDiag.syncCacheTlbNoops;
    std::vector<std::string> liftUnsupportedLines;
    for (const auto& [label, count] : liftDiag.unsupported) {
        liftUnsupportedLines.push_back(label + " x" + std::to_string(count));
    }
    std::cout << "[LIFTER] Diagnostica: " << liftSummary.str() << "\n";
    for (const auto& line : liftUnsupportedLines) {
        std::cout << "[LIFTER]   non supportata: " << line << "\n";
    }
    if (liftDiag.unsupportedTotal != 0) {
        std::cout << "[LIFTER] ATTENZIONE: " << liftDiag.unsupportedTotal
                  << " istruzioni non supportate nel lifting (commentate nel C++ generato)\n";
    }

    // Chunk bilanciati per dimensione dei corpi (chunk 0 = file principale).
    // Con --split 1 si conserva l'ordine originale: output identico al legacy.
    std::vector<std::vector<size_t>> chunks((size_t)splitCount);
    if (splitCount == 1) {
        for (size_t i = 0; i < bodies.size(); ++i) chunks[0].push_back(i);
    } else {
        std::vector<size_t> order(bodies.size());
        std::iota(order.begin(), order.end(), (size_t)0);
        std::sort(order.begin(), order.end(),
                  [&](size_t a, size_t b) { return bodies[a].size() > bodies[b].size(); });
        std::vector<size_t> chunkBytes((size_t)splitCount, 0);
        for (size_t idx : order) {
            size_t best = 0;
            for (size_t c = 1; c < (size_t)splitCount; ++c)
                if (chunkBytes[c] < chunkBytes[best]) best = c;
            chunks[best].push_back(idx);
            chunkBytes[best] += bodies[idx].size();
        }
        for (auto& ch : chunks) std::sort(ch.begin(), ch.end());
    }
    std::cout << "[SPLIT] Suddivisione in " << chunks.size() << " TU...\n";
    for (size_t c = 0; c < chunks.size(); ++c) {
        std::cout << "[SPLIT] TU " << c << ": " << chunks[c].size() << " funzioni\n";
    }

    // Rimuove i file parte e l'header condiviso di generazioni precedenti
    // (evita duplicati in link e header stale dopo un passaggio a --split 1).
    std::filesystem::path outFs(outputPath);
    const std::string outStem = outFs.stem().string();
    const std::string sharedHeaderName = outStem + "_shared.hpp";
    const std::filesystem::path sharedHeaderPath = outFs.parent_path() / sharedHeaderName;
    const bool useSharedHeader = (splitCount > 1);

    int removedOldParts = 0;
    int removedOldShared = 0;
    {
        std::filesystem::path dir = outFs.parent_path();
        if (dir.empty()) dir = ".";
        std::string prefix = outStem + "_";
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec) break;
            std::string name = entry.path().filename().string();
            if (name == sharedHeaderName) {
                if (std::filesystem::remove(entry.path(), ec)) {
                    ++removedOldShared;
                    std::cout << "[CLEAN] Rimosso header condiviso precedente: " << name << "\n";
                }
                continue;
            }
            if (entry.path().extension() != ".cpp") continue;
            if (name.size() <= prefix.size() + 4) continue;
            if (name.compare(0, prefix.size(), prefix) != 0) continue;
            std::string mid = name.substr(prefix.size(), name.size() - prefix.size() - 4);
            if (!mid.empty() && std::all_of(mid.begin(), mid.end(),
                                            [](unsigned char ch) { return std::isdigit(ch); })) {
                if (std::filesystem::remove(entry.path(), ec)) {
                    ++removedOldParts;
                    std::cout << "[CLEAN] Rimosso file parte precedente: " << name << "\n";
                }
            }
        }
    }
    std::cout << "[CLEAN] File parte precedenti rimossi: " << removedOldParts << "\n";
    if (removedOldShared != 0) {
        std::cout << "[CLEAN] Header condiviso precedente rimosso: " << removedOldShared << "\n";
    }

    std::ostringstream out;
    std::string sharedHeaderText;

    if (useSharedHeader) {
        // Preambolo e prototipi comuni a tutti i TU, scritti una sola volta:
        // i file .cpp lo includono invece di ripetere include e migliaia di prototipi.
        std::ostringstream shared;
        shared << "// Codice generato automaticamente da Wii Universal AOT Recompiler (header condiviso)\n";
        shared << "#pragma once\n";
        shared << "#ifndef NOMINMAX\n";
        shared << "#define NOMINMAX\n";
        shared << "#endif\n";
        shared << "#ifdef _WIN32\n";
        shared << "#include <windows.h>\n";
        shared << "#endif\n";
        shared << "#include <iostream>\n";
        shared << "#include <string>\n";
        shared << "#include <cstdlib>\n";
        shared << "#include <thread>\n";
        shared << "#include <chrono>\n";
        shared << "#include <algorithm>\n";
        shared << "#include \"wii_runtime.hpp\"\n";
        shared << "#include \"ppc_bitops.hpp\"\n";
        shared << "#include \"mod_engine.hpp\"\n";
        shared << "#include \"rel_runtime.hpp\"\n";
        shared << "using namespace WiiPort;\n\n";
        shared << "namespace WiiPort { extern PPCContext g_GameContext; }\n\n";
        shared << "// Prototipi delle funzioni ricompilate\n";
        for (uint32_t addr : lifter.discoveredFunctions) {
            shared << "void " << lifter.GetFunctionName(addr) << "(PPCContext* ctx);\n";
        }
        shared << "\n";
        sharedHeaderText = shared.str();
        std::ofstream sf(sharedHeaderPath);
        if (!sf.is_open()) {
            std::cerr << "Impossibile creare l'header condiviso: " << sharedHeaderPath.string() << "\n";
            return 1;
        }
        sf << sharedHeaderText;
        sf.close();
        std::cout << "[OUTPUT] Scritto header condiviso " << sharedHeaderPath.string()
                  << " (" << sharedHeaderText.size() << " byte)\n";

        out << "// Codice generato automaticamente da Wii Universal AOT Recompiler (file principale)\n";
        out << "#include \"" << sharedHeaderName << "\"\n\n";
        out << "namespace WiiPort { PPCContext g_GameContext; }\n\n";
    } else {
        // Header del file generato (legacy a file unico, --split 1)
        out << "// Codice generato automaticamente da Wii Universal AOT Recompiler\n";
        out << "#ifndef NOMINMAX\n";
        out << "#define NOMINMAX\n";
        out << "#endif\n";
        out << "#ifdef _WIN32\n";
        out << "#include <windows.h>\n";
        out << "#endif\n";
        out << "#include <iostream>\n";
        out << "#include <string>\n";
        out << "#include <cstdlib>\n";
        out << "#include <thread>\n";
        out << "#include <chrono>\n";
        out << "#include <algorithm>\n";
        out << "#include \"wii_runtime.hpp\"\n";
        out << "#include \"ppc_bitops.hpp\"\n";
        out << "#include \"mod_engine.hpp\"\n";
        out << "#include \"rel_runtime.hpp\"\n";
        out << "using namespace WiiPort;\n\n";
        out << "namespace WiiPort { PPCContext g_GameContext; }\n\n";
    }

    out << "// Hook nativo ad alta efficienza per sincronizzazione VSync\n";
    out << "static void Hook_VIDEO_WaitVSync(PPCContext* ctx) {\n";
    if (viRetraceHandlerAddr != 0) {
        out << "    PPCContext saved = *ctx;\n";
        out << "    PPCContext cbCtx = *ctx;\n";
        out << "    cbCtx.r[1] -= 64;\n";
        out << "    cbCtx.r[3] = 4;\n";
        out << "    cbCtx.r[4] = 0;\n";
        out << "    cbCtx.lr = 0;\n";
        out << "    g_Memory.Call(" << H(viRetraceHandlerAddr) << ", &cbCtx);\n";
        out << "    *ctx = saved;\n";
    } else if (retraceCountOff != 0) {
        out << "    if (ctx->r[13] >= 0x80000000 && ctx->r[13] < 0x88000000) {\n";
        out << "        uint32_t off = (ctx->r[13] + (uint32_t)(int32_t)" << retraceCountOff << ") & (MEM1_SIZE - 1);\n";
        out << "        uint32_t val = WII_BYTESWAP32(*reinterpret_cast<uint32_t*>(g_Memory.mem1 + off));\n";
        out << "        *reinterpret_cast<uint32_t*>(g_Memory.mem1 + off) = WII_BYTESWAP32(val + 1);\n";
        out << "    }\n";
    }
    out << "    ctx->r[3] = 1;\n";
    out << "    g_Memory.frameReady = true;\n";
    out << "    std::this_thread::sleep_for(std::chrono::milliseconds(16));\n";
    out << "}\n\n";

    // Prototipi di tutte le funzioni scoperte (con header condiviso sono gia' dichiarati li')
    if (!useSharedHeader) {
        out << "// Prototipi delle funzioni ricompilate\n";
        for (uint32_t addr : lifter.discoveredFunctions) {
            out << "void " << lifter.GetFunctionName(addr) << "(PPCContext* ctx);\n";
        }
        out << "\n";
    }

    // Corpi delle funzioni del chunk principale (gli altri chunk vanno nei file parte)
    for (size_t idx : chunks[0]) {
        out << bodies[idx];
    }

    // Generazione della funzione di inizializzazione della Dispatch Table
    out << "// Registrazione della Global Dispatch Table\n";
    out << "void InitializeGameDispatchTable() {\n";
    out << "    Log(\"[PHASE] InitializeGameDispatchTable: registrazione funzioni...\");\n";
    for (uint32_t addr : lifter.discoveredFunctions) {
        out << "    g_Memory.RegisterFunction(" << H(addr) << ", &" << lifter.GetFunctionName(addr) << ");\n";
    }
    if (waitVSyncAddr != 0) {
        out << "    g_Memory.RegisterFunction(" << H(waitVSyncAddr) << ", [](PPCContext* ctx) {\n";
        out << "        if (g_Memory.IsTuxedoKernel()) { " << lifter.GetFunctionName(waitVSyncAddr) << "(ctx); return; }\n";
        out << "        Hook_VIDEO_WaitVSync(ctx);\n";
        out << "    });\n";
    }
    out << "    Log(\"[PHASE] InitializeGameDispatchTable: registrate \" + std::to_string(g_Memory.registeredFunctionCount) + \" funzioni\");\n";
    out << "}\n\n";

    // Patch alle variabili SDA di libogc (arena MEM1). Gli offset sono derivati dal codice del DOL;
    // i valori "storici" (offset fissi) si applicano solo se il layout e' identico al DOL di riferimento.
    out << "// Variabili SDA di libogc relative all'arena MEM1\n";
    out << "static void ApplyArenaHiSdaPatches(uint32_t r13) {\n";
    out << "    if (r13 == 0) return;\n";
    out << "    uint32_t newHi = 0x80000000 + (uint32_t)MEM1_SIZE - 0x1000;\n";
    if (haveArenaOffsets) {
        out << "    g_Memory.Write32(r13 + (uint32_t)(int32_t)" << arena1HiOff << ", newHi);\n";
    }
    if (libogc.sameLayoutAsReference) {
        out << "    g_Memory.Write32(r13 + 552, newHi);\n";
    }
    out << "}\n\n";
    out << "static void ApplyInitialSdaPatches(uint32_t r13) {\n";
    out << "    if (r13 == 0) return;\n";
    out << "    ApplyArenaHiSdaPatches(r13);\n";
    if (haveArenaOffsets) {
        out << "    g_Memory.Write32(r13 + (uint32_t)(int32_t)" << arena1LoOff << ", g_Memory.arenaLo);\n";
    }
    if (libogc.sameLayoutAsReference) {
        out << "    g_Memory.Write32(r13 + 132, 0xDEADBEEF);\n";
        out << "    g_Memory.Write32(r13 + 144, 0x00000001);\n";
        out << "    g_Memory.Write32(r13 + 556, g_Memory.arenaLo);\n";
        out << "    g_Memory.Write32(r13 + 580, 0x90002000);\n";
        out << "    g_Memory.Write32(r13 + 576, 0x933E0000);\n";
    }
    out << "}\n\n";

    out << "int StartRecompiledGame() {\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: avvio\");\n";
    out << "    // Il percorso del gioco non e' cotto nel codice generato: argv[1], poi WII_GAME_PATH.\n";
    out << "    std::string gamePath;\n";
    out << "    if (__argc >= 2) gamePath = __argv[1];\n";
    out << "    if (gamePath.empty()) {\n";
    out << "        if (const char* env = std::getenv(\"WII_GAME_PATH\")) gamePath = env;\n";
    out << "    }\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: caricamento gioco (path='\" + gamePath + \"')...\");\n";
    out << "    // Se gamePath e' vuoto, LoadDol usa game_path.txt (scritto dalla GUI) o boot.dol.\n";
    out << "    if (!g_Memory.LoadDol(gamePath)) {\n";
    out << "        Log(\"[NATIVE] Nessun gioco caricato: passa il percorso come primo argomento, imposta WII_GAME_PATH o usa la GUI.\");\n";
    out << "        return 1;\n";
    out << "    }\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: gioco caricato, inizializzo dispatch table...\");\n";
    out << "    InitializeGameDispatchTable();\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: dispatch table pronta\");\n";
    out << "    if (const char* relName = std::getenv(\"WII_REL_MODULE\")) {\n";
    out << "        if (relName[0]) {\n";
    out << "            Log(std::string(\"[PHASE] Caricamento modulo REL: \") + relName);\n";
    out << "            LoadRelModuleFromDisc(relName);\n";
    out << "        }\n";
    out << "    }\n";

    // Diagnostica degli hook: conteggio di quelli emessi e motivo dei saltati da emitHook.
    // Il riepilogo viene scritto a runtime dopo la registrazione di tutti gli hook.
    size_t hooksEmitted = 0;
    std::vector<std::string> hooksSkipped;

    // Heap nativo: parte sopra il bss del DOL (non su un indirizzo fisso)
    out << "    static uint32_t s_NativeHeap = ((std::max)(0x80600000u, g_Memory.arenaLo + 0x00100000u) + 31u) & ~31u;\n";
    out << "    static const uint32_t s_NativeHeapBase = s_NativeHeap;\n";
    out << "    static uint32_t s_NativeHeapFreeList = 0;\n";
    out << "    static bool s_SysInitDone = false;\n";
    out << "    static auto nativeAlloc = [](uint32_t align, uint32_t sz, bool zero) -> uint32_t {\n";
    out << "        if (align < 32u || (align & (align - 1u)) != 0 || align > 0x00100000u) align = 32u;\n";
    out << "        if (sz == 0u) sz = 32u;\n";
    out << "        uint32_t ptr = (s_NativeHeap + 4u + align - 1u) & ~(align - 1u);\n";
    out << "        uint32_t end = (ptr + sz + 31u) & ~31u;\n";
    out << "        s_NativeHeap = end;\n";
    out << "        uint32_t chunkBytes = (end - (ptr - 4u)) & ~3u;\n";
    out << "        g_Memory.Write32(ptr - 4u, chunkBytes | 1u);\n";
    out << "        if (zero) {\n";
    out << "            for (uint32_t i = 0; i < sz; ++i) g_Memory.Write8(ptr + i, 0);\n";
    out << "        }\n";
    out << "        return ptr;\n";
    out << "    };\n\n";

    if (waitVSyncAddr != 0) {
        out << "    g_ModEngine.RegisterPreHook(" << H(waitVSyncAddr) << ", [](PPCContext* ctx) -> bool {\n";
        out << "        if (g_Memory.IsTuxedoKernel()) return false; // tuxedo: VIDEO_WaitVSync reale (LWP_ThreadSleep su video_queue)\n";
        out << "        Hook_VIDEO_WaitVSync(ctx);\n";
        out << "        return true;\n";
        out << "    });\n\n";
        ++hooksEmitted;
    }

    // Emette un hook solo se la funzione e' stata riconosciuta nel DOL, usando l'indirizzo TROVATO.
    auto emitHookAt = [&](uint32_t a, const char* key, const char* comment, const char* body) {
        out << "    // " << comment << " [" << key << " @ " << H(a) << "]\n";
        out << "    g_ModEngine.RegisterPreHook(" << H(a) << ", [](PPCContext* ctx) -> bool {\n" << body << "    });\n\n";
        ++hooksEmitted;
    };
    auto emitHook = [&](const char* key, const char* comment, const char* body) {
        if (!libogc.Has(key)) {
            std::string reason = "non trovata";
            if (libogc.IsOptionalImport(key)) reason = "opzionale";
            else if (std::find(libogc.ambiguous.begin(), libogc.ambiguous.end(), key) != libogc.ambiguous.end()) reason = "ambigua";
            else if (libogc.IsInlined(key)) reason = "inlined";
            hooksSkipped.push_back(std::string(key) + " (" + reason + ")");
            return;
        }
        emitHookAt(libogc.Get(key), key, comment, body);
    };

    // ---- bootstrap / init ----
    emitHook("crt0", "Diagnostica crt0", R"HK(        Log("[DIAG] crt0 entry, LR=" + HexStr(ctx->lr) + " SP=" + HexStr(ctx->r[1]));
        return false;
)HK");
    // I costruttori statici C++ (__init_user_runtime -> __init_cpp -> __init_array) sono codice
    // del gioco: bypassarli lascia i globali (std::string, std::map, ...) a zero.
    emitHook("init_user_rt", "Esegue __init_user_runtime", R"HK(        Log("[INIT] __init_user_runtime: esecuzione costruttori statici");
        return false;
)HK");
    if (libogc.sameLayoutAsReference && dol.IsCodeAddress(kLegacyInitCpp)) {
        emitHookAt(kLegacyInitCpp, "init_cpp", "Bypass __init_cpp (solo layout di riferimento)", R"HK(        Log("[INIT] Bypass __init_cpp");
        return true;
)HK");
    }
    emitHook("init_array", "Esegue __init_array", R"HK(        Log("[INIT] __init_array: esecuzione costruttori statici");
        return false;
)HK");
    emitHook("register_frame", "Bypass __register_frame_info", R"HK(        Log("[INIT] Bypass __register_frame_info");
        return true;
)HK");

    // ---- video ----
    emitHook("vi_write_i2c", "Evita il bit-banging I2C verso l'encoder TV", R"HK(        return true;
)HK");
    emitHook("vi_init_encoder", "Evita l'init dell'encoder video", R"HK(        return true;
)HK");
    emitHook("video_init", "Diagnostica VIDEO_Init", R"HK(        Log("[DIAG] VIDEO_Init entry, LR=" + HexStr(ctx->lr));
        return false;
)HK");
    emitHook("con_initex", "Diagnostica CON_InitEx", R"HK(        Log("[DIAG] CON_InitEx entry, LR=" + HexStr(ctx->lr));
        return false;
)HK");
    // VIDEO_SetNextFramebuffer: cattura soltanto l'indirizzo XFB (validato) e lascia eseguire la
    // funzione originale, che aggiorna da sola le strutture interne di libogc.
    if (libogc.IsInlined("video_setnextfb")) {
        // Variante inlined: addr punta alla funzione contenente, r3 non e' l'XFB. Solo
        // diagnostica: lo store TFBL/BFBL vero viene catturato dalla decode dei registri VI.
        emitHookAt(libogc.Get("video_setnextfb"), "video_setnextfb", "Diagnostica (variante inlined)", R"HK(        Log("[DIAG] VIDEO_SetNextFramebuffer inlined: XFB via registri VI_TFBL/BFBL");
        return false;
)HK");
    } else {
        emitHook("video_setnextfb", "Cattura l'indirizzo XFB", R"HK(        g_Memory.SetXfbAddress(ctx->r[3], "VIDEO_SetNextFramebuffer");
        return false;
)HK");
    }

    // ---- arena / sistema ----
    emitHook("arena1lo", "SYS_GetArena1Lo: parte dopo il bss del DOL", R"HK(        ctx->r[3] = g_Memory.arenaLo;
        return true;
)HK");
    emitHook("arena1hi", "SYS_GetArena1Hi: arena MEM1 nativa a 128 MB", R"HK(        ctx->r[3] = 0x80000000 + (uint32_t)MEM1_SIZE - 0x1000;
        return true;
)HK");
    emitHook("subsys_init", "Bypass init sottosistemi hardware libogc (IRQ/LWP/RTC)", R"HK(        Log("[LIBOGC] Bypass subsys hardware init");
        return true;
)HK");
    emitHook("lwp_heap_alloc", "__lwp_heap_allocate: heap nativo con free-list", R"HK(        uint32_t size = ctx->r[4];
        if (size == 0u) size = 8u;
        // Header del blocco nativo: [ptr-8]=size, [ptr-4]=magic 0x4E415446 ("NATF").
        // I blocchi liberati da __lwp_heap_free vengono riusati (first-fit) per non
        // far crescere l'heap in modo illimitato.
        uint32_t prev = 0;
        uint32_t cur = s_NativeHeapFreeList;
        while (cur != 0) {
            uint32_t bsz = g_Memory.Read32(cur - 8u);
            uint32_t next = g_Memory.Read32(cur);
            if (bsz >= size) {
                if (prev != 0) g_Memory.Write32(prev, next); else s_NativeHeapFreeList = next;
                uint32_t cap = bsz;
                for (uint32_t i = 0; i < (cap < size + 32u ? cap : size + 32u); ++i) g_Memory.Write8(cur + i, 0);
                g_Memory.Write32(cur - 8u, bsz);
                g_Memory.Write32(cur - 4u, 0x4E415446u);
                ctx->r[3] = cur;
                return true;
            }
            prev = cur;
            cur = next;
        }
        uint32_t ptr = (s_NativeHeap + 8u + 31u) & ~31u;
        uint32_t end = (ptr + size + 31u) & ~31u;
        if (end < ptr || end > s_NativeHeapBase + 0x07000000u) { ctx->r[3] = 0; return true; }
        s_NativeHeap = end;
        for (uint32_t i = 0; i < size; ++i) g_Memory.Write8(ptr + i, 0);
        g_Memory.Write32(ptr - 8u, size);
        g_Memory.Write32(ptr - 4u, 0x4E415446u);
        ctx->r[3] = ptr;
        static int s_heapLog = 0;
        if (s_heapLog < 24) {
            ++s_heapLog;
            Log("[LWP_HEAP] Allocati " + std::to_string(size) + " bytes a " + HexStr(ptr) + " da LR=" + HexStr(ctx->lr));
        }
        return true;
)HK");
    emitHook("lwp_heap_free", "__lwp_heap_free: libera blocco del heap nativo", R"HK(        uint32_t ptr = ctx->r[4];
        if (ptr >= s_NativeHeapBase && ptr < s_NativeHeap && (ptr & 31u) == 0u &&
            g_Memory.Read32(ptr - 4u) == 0x4E415446u) {
            g_Memory.Write32(ptr - 4u, 0u);
            g_Memory.Write32(ptr, s_NativeHeapFreeList);
            s_NativeHeapFreeList = ptr;
            ctx->r[3] = 1;
        } else {
            ctx->r[3] = 0;
        }
        return true;
)HK");
    emitHook("lwp_dispatch_a", "__lwp_thread_dispatch (A)", R"HK(        return true;
)HK");
    emitHook("lwp_dispatch_b", "__lwp_thread_dispatch (B)", R"HK(        return true;
)HK");

    // ---- WPAD ----
    emitHook("wpad_init", "WPAD_Init", R"HK(        // tuxedo (libogc 3.x): WPAD_Init/BTE reali, cosi' wiiuse puo' collegarsi al
        // Wiimote virtuale via BT e popolare WPAD_Data per i giochi che usano WPAD_Probe/Data.
        if (g_Memory.IsTuxedoKernel()) return false;
        Log("[WPAD] WPAD_Init bypass: ritorno OK (0)");
        ctx->r[3] = 0;
        return true;
)HK");
    emitHook("wpad_a", "WPAD (A) - ScanPads", R"HK(        if (g_Memory.IsTuxedoKernel()) return false;
        ctx->r[3] = 1;
        return true;
)HK");
    emitHook("wpad_b", "WPAD_ButtonsDown con input da tastiera", R"HK(        // tuxedo: gli indirizzi risolti dall'euristica non corrispondono a
        // ButtonsDown/Held (0x800950C8 e' WPAD_Data): lascia eseguire il codice reale.
        if (g_Memory.IsTuxedoKernel()) return false;
        static uint32_t s_LastHeldKeys = 0;
        uint32_t cur = 0;
        if ((GetAsyncKeyState(VK_RETURN) & 0x8000) || (GetAsyncKeyState(VK_SPACE) & 0x8000) || (GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState('Z') & 0x8000)) cur |= 0x0008; // A
        if ((GetAsyncKeyState('X') & 0x8000) || (GetAsyncKeyState('B') & 0x8000) || (GetAsyncKeyState(VK_BACK) & 0x8000)) cur |= 0x0004; // B
        if ((GetAsyncKeyState('1') & 0x8000) || (GetAsyncKeyState(VK_NUMPAD1) & 0x8000)) cur |= 0x0002; // 1
        if ((GetAsyncKeyState('2') & 0x8000) || (GetAsyncKeyState(VK_NUMPAD2) & 0x8000)) cur |= 0x0001; // 2
        if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) || (GetAsyncKeyState('H') & 0x8000)) cur |= 0x0080; // HOME
        if (GetAsyncKeyState(VK_LEFT) & 0x8000) cur |= 0x0100; // LEFT
        if (GetAsyncKeyState(VK_RIGHT) & 0x8000) cur |= 0x0200; // RIGHT
        if (GetAsyncKeyState(VK_DOWN) & 0x8000) cur |= 0x0400; // DOWN
        if (GetAsyncKeyState(VK_UP) & 0x8000) cur |= 0x0800; // UP
        if ((GetAsyncKeyState(VK_OEM_PLUS) & 0x8000) || (GetAsyncKeyState('E') & 0x8000)) cur |= 0x1000; // PLUS
        if ((GetAsyncKeyState(VK_OEM_MINUS) & 0x8000) || (GetAsyncKeyState('Q') & 0x8000)) cur |= 0x0010; // MINUS
        { // stato tasti runtime (btPadInput e' nel layout wiiuse upstream): converti nel layout libogc tuxedo
            uint16_t pad = g_Memory.wpadButtons.load(std::memory_order_relaxed);
            if (pad & 0x0800) cur |= 0x0008; // A
            if (pad & 0x0400) cur |= 0x0004; // B
            if (pad & 0x0200) cur |= 0x0002; // ONE
            if (pad & 0x0100) cur |= 0x0001; // TWO
            if (pad & 0x1000) cur |= 0x0010; // MINUS
            if (pad & 0x0010) cur |= 0x1000; // PLUS
            if (pad & 0x8000) cur |= 0x0080; // HOME
            if (pad & 0x0001) cur |= 0x0100; // LEFT
            if (pad & 0x0002) cur |= 0x0200; // RIGHT
            if (pad & 0x0004) cur |= 0x0400; // DOWN
            if (pad & 0x0008) cur |= 0x0800; // UP
        }

        uint32_t down = cur & ~s_LastHeldKeys;
        s_LastHeldKeys = cur;
        ctx->r[3] = (ctx->r[3] == 0) ? down : 0;
        return true;
)HK");
    emitHook("wpad_c", "WPAD_ButtonsHeld con input da tastiera", R"HK(        if (g_Memory.IsTuxedoKernel()) return false;
        uint32_t cur = 0;
        if ((GetAsyncKeyState(VK_RETURN) & 0x8000) || (GetAsyncKeyState(VK_SPACE) & 0x8000) || (GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState('Z') & 0x8000)) cur |= 0x0008; // A
        if ((GetAsyncKeyState('X') & 0x8000) || (GetAsyncKeyState('B') & 0x8000) || (GetAsyncKeyState(VK_BACK) & 0x8000)) cur |= 0x0004; // B
        if ((GetAsyncKeyState('1') & 0x8000) || (GetAsyncKeyState(VK_NUMPAD1) & 0x8000)) cur |= 0x0002; // 1
        if ((GetAsyncKeyState('2') & 0x8000) || (GetAsyncKeyState(VK_NUMPAD2) & 0x8000)) cur |= 0x0001; // 2
        if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) || (GetAsyncKeyState('H') & 0x8000)) cur |= 0x0080; // HOME
        if (GetAsyncKeyState(VK_LEFT) & 0x8000) cur |= 0x0100; // LEFT
        if (GetAsyncKeyState(VK_RIGHT) & 0x8000) cur |= 0x0200; // RIGHT
        if (GetAsyncKeyState(VK_DOWN) & 0x8000) cur |= 0x0400; // DOWN
        if (GetAsyncKeyState(VK_UP) & 0x8000) cur |= 0x0800; // UP
        if ((GetAsyncKeyState(VK_OEM_PLUS) & 0x8000) || (GetAsyncKeyState('E') & 0x8000)) cur |= 0x1000; // PLUS
        if ((GetAsyncKeyState(VK_OEM_MINUS) & 0x8000) || (GetAsyncKeyState('Q') & 0x8000)) cur |= 0x0010; // MINUS
        { // stato tasti runtime -> layout libogc tuxedo
            uint16_t pad = g_Memory.wpadButtons.load(std::memory_order_relaxed);
            if (pad & 0x0800) cur |= 0x0008; // A
            if (pad & 0x0400) cur |= 0x0004; // B
            if (pad & 0x0200) cur |= 0x0002; // ONE
            if (pad & 0x0100) cur |= 0x0001; // TWO
            if (pad & 0x1000) cur |= 0x0010; // MINUS
            if (pad & 0x0010) cur |= 0x1000; // PLUS
            if (pad & 0x8000) cur |= 0x0080; // HOME
            if (pad & 0x0001) cur |= 0x0100; // LEFT
            if (pad & 0x0002) cur |= 0x0200; // RIGHT
            if (pad & 0x0004) cur |= 0x0400; // DOWN
            if (pad & 0x0008) cur |= 0x0800; // UP
        }

        ctx->r[3] = (ctx->r[3] == 0) ? cur : 0;
        return true;
)HK");
    emitHook("wpad_d", "WPAD (D)", R"HK(        if (g_Memory.IsTuxedoKernel()) return false;
        ctx->r[3] = 0;
        return true;
)HK");

    // ---- IOS / IPC / DSP ----
    emitHook("si_init", "__si_init (Serial Interface: polling canali controller)", R"HK(        Log("[SI] Hook __si_init bypass: input controller gestito dal runtime (WPAD/PAD)");
        ctx->r[3] = 0;
        return true;
)HK");
    emitHook("dsp_init", "DSP_Init: originale (registra handler IRQ DSP nel guest)", R"HK(        // NON bypassare: DSP_Init registra l'handler degli IRQ DSP e avvia la mailbox;
        // senza, le callback audio (AESND/AX) non vengono mai sbloccate.
        return false;
)HK");
    emitHook("gx_drawdone", "GX_DrawDone / GX_WaitDrawDone: esecuzione sincrona su host", R"HK(        g_Memory.gx.peStatus |= 0x000Cu;
        return true;
)HK");
    // SYS_Init deve girare per davvero: installa il vettore eccezioni (0x80000500),
    // registra l'handler IRQ IPC (__ipc_interrupthandler) e inizializza lowmem/tuxedo.
    emitHook("sys_init", "SYS_Init: esecuzione reale (vettore IRQ + IPC handler)", R"HK(        Log("[SYS] SYS_Init reale da LR=" + HexStr(ctx->lr));
        return false;
)HK");

    // ---- allocatori / newlib ----
    emitHook("memset", "memset: wrapper ricorsivo", R"HK(        uint32_t dst = ctx->r[3];
        uint8_t value = (uint8_t)ctx->r[4];
        uint32_t size = ctx->r[5];
        for (uint32_t i = 0; i < size; ++i) g_Memory.Write8(dst + i, value);
        return true;
)HK");
    emitHook("memalign", "memalign", R"HK(        uint32_t align = ctx->r[3];
        uint32_t size = ctx->r[4];
        uint32_t prev = nativeAlloc(align, size, true);
        ctx->r[3] = prev;
        Log("[MEMALIGN] Alloca align=" + std::to_string(align) + " size=" + std::to_string(size) + " -> " + HexStr(prev));
        return true;
)HK");
    emitHook("memalign_r", "_memalign_r", R"HK(        uint32_t align = ctx->r[4];
        uint32_t size = ctx->r[5];
        uint32_t prev = nativeAlloc(align, size, true);
        ctx->r[3] = prev;
        Log("[_MEMALIGN_R] Alloca align=" + std::to_string(align) + " size=" + std::to_string(size) + " -> " + HexStr(prev));
        return true;
)HK");
    emitHook("free", "free", R"HK(        return true;
)HK");
    emitHook("free_r", "_free_r", R"HK(        return true;
)HK");
    emitHook("exit", "exit: uscita ordinata", R"HK(        Log("[EXIT] Richiesta uscita ordinata dal gioco da LR=" + HexStr(ctx->lr));
        // exit() non ritorna: segnala al main loop host di chiudere il runtime e
        // parcheggia il thread ospite (evita di proseguire nel codice dopo exit()).
        g_Memory.guestExitRequested.store(true, std::memory_order_release);
        for (;;) std::this_thread::sleep_for(std::chrono::milliseconds(50));
)HK");
    emitHook("sbrk_r", "_sbrk_r: heap continuo per malloc/calloc", R"HK(        int32_t incr = (int32_t)ctx->r[4];
        uint32_t prev = s_NativeHeap;
        if (incr > 0) {
            s_NativeHeap = (s_NativeHeap + incr + 31) & ~31;
        }
        ctx->r[3] = prev;
        Log("[SBRK] Heap alloca: " + std::to_string(incr) + " bytes -> " + HexStr(prev) + " (nuovo break: " + HexStr(s_NativeHeap) + ")");
        return true;
)HK");
    emitHook("abort", "abort: diagnostica", R"HK(        Log("[CRITICAL] abort() chiamato da LR=" + HexStr(ctx->lr));
        std::cerr << "[CRITICAL] abort() chiamato da LR=" << HexStr(ctx->lr) << "\n";
        return false;
)HK");
    emitHook("calloc", "calloc", R"HK(        uint32_t num = ctx->r[3];
        uint32_t size = ctx->r[4];
        uint32_t total = num * size;
        uint32_t prev = nativeAlloc(32, total, true);
        ctx->r[3] = prev;
        Log("[CALLOC] Alloca " + std::to_string(num) + " x " + std::to_string(size) + " (" + std::to_string(total) + " bytes) -> " + HexStr(prev));
        return true;
)HK");
    emitHook("calloc_r", "_calloc_r", R"HK(        uint32_t num = ctx->r[4];
        uint32_t size = ctx->r[5];
        uint32_t total = num * size;
        uint32_t prev = nativeAlloc(32, total, true);
        ctx->r[3] = prev;
        Log("[_CALLOC_R] Alloca " + std::to_string(num) + " x " + std::to_string(size) + " (" + std::to_string(total) + " bytes) -> " + HexStr(prev));
        return true;
)HK");
    emitHook("malloc", "malloc", R"HK(        uint32_t size = ctx->r[3];
        uint32_t prev = nativeAlloc(32, size, true);
        ctx->r[3] = prev;
        // Log dettagliato per le prime 32 allocazioni e per quelle grandi; poi silenzio.
        static uint32_t s_MallocLogN = 0;
        const bool logIt = (s_MallocLogN < 32) || (size >= 4096);
        if (s_MallocLogN < 0xFFFFFFFFu) ++s_MallocLogN;
        if (logIt) Log("[MALLOC] Alloca " + std::to_string(size) + " bytes -> " + HexStr(prev) + " (nuovo break: " + HexStr(s_NativeHeap) + ")");
        return true;
)HK");
    emitHook("malloc_r", "_malloc_r", R"HK(        uint32_t size = ctx->r[4];
        uint32_t prev = nativeAlloc(32, size, true);
        ctx->r[3] = prev;
        Log("[_MALLOC_R] Alloca " + std::to_string(size) + " bytes -> " + HexStr(prev) + " (nuovo break: " + HexStr(s_NativeHeap) + ")");
        return true;
)HK");
    emitHook("write_r", "_write_r: stdout/stderr del gioco sulla console", R"HK(        uint32_t fd = ctx->r[4];
        uint32_t ptr = ctx->r[5];
        uint32_t len = ctx->r[6];
        if ((fd == 1 || fd == 2) && len > 0 && len < 65536) {
            std::string text;
            for (uint32_t i = 0; i < len; ++i) {
                char c = (char)g_Memory.Read8(ptr + i);
                text += c;
            }
            std::cout << text << std::flush;
            Log("[CONSOLE] " + text);
        }
        return false;
)HK");

    uint32_t consoleWriteAddr = libogc.Get("console_write");
    if (consoleWriteAddr == 0 && libogc.sameLayoutAsReference) {
        consoleWriteAddr = 0x80014BA0;
    }
    uint32_t printfAddr = libogc.Get("printf");
    if (printfAddr == 0 && libogc.sameLayoutAsReference) {
        printfAddr = 0x80032CA8;
    }
    uint32_t putsAddr = libogc.Get("puts");

    if (consoleWriteAddr != 0) {
        ++hooksEmitted;
        out << "    // __console_write: mirror output console libogc sui log nativi\n";
        out << "    g_ModEngine.RegisterPreHook(" << H(consoleWriteAddr) << ", [](PPCContext* ctx) -> bool {\n";
        out << "        uint32_t ptr = ctx->r[5];\n";
        out << "        uint32_t len = ctx->r[6];\n";
        out << "        if (len > 0 && len < 65536) {\n";
        out << "            std::string text;\n";
        out << "            for (uint32_t i = 0; i < len; ++i) {\n";
        out << "                char c = (char)g_Memory.Read8(ptr + i);\n";
        out << "                text += c;\n";
        out << "            }\n";
        out << "            std::cout << text << std::flush;\n";
        out << "            Log(\"[CONSOLE] \" + text);\n";
        out << "        }\n";
        out << "        return false;\n";
        out << "    });\n\n";
    }

    out << "    static const uint32_t s_ConsoleWriteAddr = " << H(consoleWriteAddr) << ";\n\n";

    auto EmitConsoleWriteCall = [&](const char* strVar) {
        out << "        if (s_ConsoleWriteAddr != 0) {\n";
        out << "            uint32_t consoleBuf = 0x87FE0000u;\n";
        out << "            for (size_t i = 0; i < " << strVar << ".size() && i < 4096; ++i) {\n";
        out << "                g_Memory.Write8(consoleBuf + (uint32_t)i, (uint8_t)" << strVar << "[i]);\n";
        out << "            }\n";
        out << "            PPCContext callCtx;\n";
        out << "            callCtx.Reset();\n";
        out << "            callCtx.r[1] = (ctx->r[1] > 0x80002000u) ? ((ctx->r[1] - 0x200u) & ~15u) : 0x87FEE000u;\n";
        out << "            callCtx.r[2] = ctx->r[2];\n";
        out << "            callCtx.r[13] = ctx->r[13];\n";
        out << "            callCtx.r[3] = 0;\n";
        out << "            callCtx.r[4] = 0;\n";
        out << "            callCtx.r[5] = consoleBuf;\n";
        out << "            callCtx.r[6] = (uint32_t)" << strVar << ".size();\n";
        out << "            callCtx.lr = 0;\n";
        out << "            g_Memory.Call(s_ConsoleWriteAddr, &callCtx);\n";
        out << "        }\n";
    };

    if (putsAddr != 0) {
        ++hooksEmitted;
        out << "    // puts: hook sicuro che preserva i registri callee-saved ed emette su console libogc\n";
        out << "    g_ModEngine.RegisterPreHook(" << H(putsAddr) << ", [](PPCContext* ctx) -> bool {\n";
        out << "        PPCContext saved = *ctx;\n";
        out << "        uint32_t strPtr = ctx->r[3];\n";
        out << "        std::string s;\n";
        out << "        for (int i = 0; i < 4096; ++i) {\n";
        out << "            char c = (char)g_Memory.Read8(strPtr + i);\n";
        out << "            if (!c) break;\n";
        out << "            s += c;\n";
        out << "        }\n";
        out << "        s += '\\n';\n";
        out << "        std::cout << s << std::flush;\n";
        out << "        Log(\"[PUTS] \" + s);\n";
        EmitConsoleWriteCall("s");
        out << "        *ctx = saved;\n";
        out << "        ctx->r[3] = (uint32_t)s.size();\n";
        out << "        return true;\n";
        out << "    });\n\n";
    }

    if (printfAddr != 0) {
        ++hooksEmitted;
        out << "    // printf: hook sicuro che preserva i registri non-volatili ed emette su console libogc\n";
        out << "    g_ModEngine.RegisterPreHook(" << H(printfAddr) << ", [](PPCContext* ctx) -> bool {\n";
        out << "        PPCContext saved = *ctx;\n";
        out << "        uint32_t fmtPtr = ctx->r[3];\n";
        out << "        std::string fmt;\n";
        out << "        for (int i = 0; i < 512; ++i) {\n";
        out << "            char c = (char)g_Memory.Read8(fmtPtr + i);\n";
        out << "            if (c == 0) break;\n";
        out << "            fmt += c;\n";
        out << "        }\n";
        out << "        std::string outStr;\n";
        out << "        size_t argIdx = 4;\n";
        out << "        size_t fpIdx = 1;\n";
        out << "        for (size_t i = 0; i < fmt.size(); ) {\n";
        out << "            if (fmt[i] == '%' && i + 1 < fmt.size()) {\n";
        out << "                if (fmt[i+1] == '%') {\n";
        out << "                    outStr += '%';\n";
        out << "                    i += 2;\n";
        out << "                    continue;\n";
        out << "                }\n";
        out << "                size_t j = i + 1;\n";
        out << "                while (j < fmt.size() && (fmt[j] == '-' || fmt[j] == '+' || fmt[j] == ' ' || fmt[j] == '#' || fmt[j] == '0' || (fmt[j] >= '0' && fmt[j] <= '9') || fmt[j] == '.' || fmt[j] == 'l' || fmt[j] == 'h' || fmt[j] == 'z')) {\n";
        out << "                    j++;\n";
        out << "                }\n";
        out << "                if (j < fmt.size()) {\n";
        out << "                    char spec = fmt[j];\n";
        out << "                    std::string specStr = fmt.substr(i, j - i + 1);\n";
        out << "                    bool isLongLong = (specStr.find(\"ll\") != std::string::npos);\n";
        out << "                    if (spec == 'f' || spec == 'F' || spec == 'e' || spec == 'E' || spec == 'g' || spec == 'G') {\n";
        out << "                        double dval = (fpIdx <= 8) ? ctx->f[fpIdx++].d : 0.0;\n";
        out << "                        char tmp[64];\n";
        out << "                        snprintf(tmp, sizeof(tmp), specStr.c_str(), dval);\n";
        out << "                        outStr += tmp;\n";
        out << "                    } else if (spec == 's') {\n";
        out << "                        uint32_t val = (argIdx <= 10) ? ctx->r[argIdx++] : 0;\n";
        out << "                        std::string sArg;\n";
        out << "                        for (int k = 0; k < 1024; ++k) {\n";
        out << "                            char sc = (char)g_Memory.Read8(val + k);\n";
        out << "                            if (sc == 0) break;\n";
        out << "                            sArg += sc;\n";
        out << "                        }\n";
        out << "                        outStr += sArg;\n";
        out << "                    } else if (spec == 'c') {\n";
        out << "                        uint32_t val = (argIdx <= 10) ? ctx->r[argIdx++] : 0;\n";
        out << "                        outStr += (char)val;\n";
        out << "                    } else if (spec == 'p') {\n";
        out << "                        uint32_t val = (argIdx <= 10) ? ctx->r[argIdx++] : 0;\n";
        out << "                        char tmp[32];\n";
        out << "                        snprintf(tmp, sizeof(tmp), \"0x%08x\", val);\n";
        out << "                        outStr += tmp;\n";
        out << "                    } else if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X' || spec == 'o') {\n";
        out << "                        if (isLongLong) {\n";
        out << "                            if (argIdx & 1) argIdx++;\n";
        out << "                            uint64_t hi = (argIdx <= 10) ? ctx->r[argIdx++] : 0;\n";
        out << "                            uint64_t lo = (argIdx <= 10) ? ctx->r[argIdx++] : 0;\n";
        out << "                            char tmp[64];\n";
        out << "                            snprintf(tmp, sizeof(tmp), specStr.c_str(), (hi << 32) | lo);\n";
        out << "                            outStr += tmp;\n";
        out << "                        } else {\n";
        out << "                            uint32_t val = (argIdx <= 10) ? ctx->r[argIdx++] : 0;\n";
        out << "                            char tmp[64];\n";
        out << "                            snprintf(tmp, sizeof(tmp), specStr.c_str(), val);\n";
        out << "                            outStr += tmp;\n";
        out << "                        }\n";
        out << "                    } else {\n";
        out << "                        outStr += specStr;\n";
        out << "                    }\n";
        out << "                    i = j + 1;\n";
        out << "                    continue;\n";
        out << "                }\n";
        out << "            }\n";
        out << "            outStr += fmt[i++];\n";
        out << "        }\n";
        out << "        std::cout << outStr << std::flush;\n";
        out << "        Log(\"[PRINTF] \" + outStr);\n";
        EmitConsoleWriteCall("outStr");
        out << "        *ctx = saved;\n";
        out << "        ctx->r[3] = (uint32_t)outStr.size();\n";
        out << "        return true;\n";
        out << "    });\n\n";
    }

    if (isRetailSdk) {
        // Auto-detect RVL_SDK OSReport: look up "Address:      Back Chain    LR Save" -> OSPanic -> (crclr cr1eq; bl OSReport),
        // with fallback to the last RVL_SDK varargs prologue after 0x80020000.
        uint32_t osReportAddr = 0;
        uint32_t backChainStrVa = 0;
        for (const auto& sec : dol.sections) {
            if (sec.size < 32) continue;
            const char* needle = "Address:      Back Chain";
            const size_t nlen = 24;
            for (size_t i = 0; i + nlen <= sec.data.size(); ++i) {
                if (std::memcmp(sec.data.data() + i, needle, nlen) == 0) {
                    backChainStrVa = sec.address + (uint32_t)i;
                    break;
                }
            }
            if (backChainStrVa) break;
        }
        auto isVarargsReportPrologue = [&](uint32_t va) -> bool {
            uint32_t w0 = 0, w1 = 0, w2 = 0, w3 = 0, w4 = 0;
            return dol.ReadInstruction(va, w0) && w0 == 0x9421FF80u &&
                   dol.ReadInstruction(va + 4, w1) && w1 == 0x7C0802A6u &&
                   dol.ReadInstruction(va + 8, w2) && w2 == 0x90010084u &&
                   dol.ReadInstruction(va + 12, w3) && (w3 & 0xFFFF0000u) == 0x40860000u &&
                   dol.ReadInstruction(va + 16, w4) && w4 == 0xD8210028u;
        };
        if (backChainStrVa != 0) {
            for (const auto& sec : dol.sections) {
                if (!sec.isText || sec.size < 16) continue;
                for (uint32_t off = 0; off + 16 <= sec.size; off += 4) {
                    uint32_t va = sec.address + off;
                    uint32_t w0 = 0, w1 = 0;
                    // crclr cr1eq (0x4CC63182) immediately followed by bl <OSReport> inside OSPanic
                    if (dol.ReadInstruction(va, w0) && w0 == 0x4CC63182u &&
                        dol.ReadInstruction(va + 4, w1) && (w1 & 0xFC000003u) == 0x48000001u) {
                        int32_t li = (int32_t)(w1 & 0x03FFFFFCu);
                        if (li & 0x02000000) li |= 0xFC000000;
                        uint32_t tgt = va + 4 + (uint32_t)li;
                        if (isVarargsReportPrologue(tgt)) {
                            osReportAddr = tgt;
                            break;
                        }
                    }
                }
                if (osReportAddr != 0) break;
            }
        }
        if (osReportAddr == 0) {
            for (const auto& sec : dol.sections) {
                if (!sec.isText || sec.size < 20) continue;
                for (uint32_t off = 0; off + 20 <= sec.size; off += 4) {
                    uint32_t va = sec.address + off;
                    if (va >= 0x80020000u && isVarargsReportPrologue(va)) {
                        osReportAddr = va;
                    }
                }
            }
        }
        if (osReportAddr != 0) {
            ++hooksEmitted;
            out << "    // RVL_SDK OSReport logger [" << H(osReportAddr) << "]\n";
            out << "    g_ModEngine.RegisterPreHook(" << H(osReportAddr) << ", [](PPCContext* ctx) -> bool {\n";
            out << "        auto readCStr = [](uint32_t addr, size_t maxLen) -> std::string {\n";
            out << "            std::string s;\n";
            out << "            if (!addr) return \"<null>\";\n";
            out << "            for (size_t i = 0; i < maxLen; ++i) {\n";
            out << "                uint8_t c = g_Memory.Read8(addr + (uint32_t)i);\n";
            out << "                if (c == 0) break;\n";
            out << "                s.push_back((c == '\\r' || c == '\\n' || c == '\\t' || (c >= 0x20 && c < 0x7F)) ? (char)c : ' ');\n";
            out << "            }\n";
            out << "            return s;\n";
            out << "        };\n";
            out << "        std::string fmt = readCStr(ctx->r[3], 512);\n";
            out << "        std::string outMsg;\n";
            out << "        int argIdx = 4;\n";
            out << "        for (size_t i = 0; i < fmt.size(); ++i) {\n";
            out << "            if (fmt[i] != '%') { outMsg.push_back(fmt[i]); continue; }\n";
            out << "            if (i + 1 < fmt.size() && fmt[i + 1] == '%') { outMsg.push_back('%'); ++i; continue; }\n";
            out << "            size_t j = i + 1;\n";
            out << "            while (j < fmt.size() && (fmt[j] == '-' || fmt[j] == '+' || fmt[j] == '0' || fmt[j] == '#' || fmt[j] == ' ' || (fmt[j] >= '0' && fmt[j] <= '9') || fmt[j] == '.' || fmt[j] == 'l' || fmt[j] == 'h')) ++j;\n";
            out << "            if (j >= fmt.size()) break;\n";
            out << "            char spec = fmt[j];\n";
            out << "            uint32_t v = (argIdx <= 10) ? ctx->r[argIdx++] : g_Memory.Read32(ctx->r[1] + 8 + 4 * (argIdx++ - 11));\n";
            out << "            if (spec == 's') outMsg += readCStr(v, 256);\n";
            out << "            else if (spec == 'd' || spec == 'i') outMsg += std::to_string((int32_t)v);\n";
            out << "            else if (spec == 'u') outMsg += std::to_string(v);\n";
            out << "            else if (spec == 'x' || spec == 'X' || spec == 'p') outMsg += HexStr(v);\n";
            out << "            else if (spec == 'c') outMsg.push_back((char)(v & 0xFF));\n";
            out << "            else outMsg += \"?\";\n";
            out << "            i = j;\n";
            out << "        }\n";
            out << "        while (!outMsg.empty() && (outMsg.back() == '\\n' || outMsg.back() == '\\r' || outMsg.back() == ' ')) outMsg.pop_back();\n";
            out << "        if (!outMsg.empty()) Log(\"[OSREPORT] \" + outMsg);\n";
            out << "        return false;\n";
            out << "    });\n\n";
        }
    }

    if (detectedMain) {
        ++hooksEmitted;
        out << "    g_ModEngine.RegisterPreHook(" << H(detectedMain) << ", [](PPCContext* ctx) -> bool {\n";
        out << "        Log(\"[NATIVE] >>> MAIN (" << H(detectedMain) << ") RAGGIUNTO CON SUCCESSO! <<<\");\n";
        out << "        ApplyArenaHiSdaPatches(ctx->r[13]);\n";
        out << "        return false;\n";
        out << "    });\n";
    }

    // Riepilogo hook: visibile a runtime sulla console e in generazione (stdout).
    std::cout << "[HOOKS] Hook emessi: " << hooksEmitted << "; saltati da emitHook: " << hooksSkipped.size() << "\n";
    for (const auto& s : hooksSkipped) {
        std::cout << "[HOOKS]   saltato: " << s << "\n";
    }
    {
        std::string summary = "[HOOKS] Funzioni libogc agganciate: " + std::to_string(libogc.addr.size()) + "/" +
                              std::to_string(WiiPort::kLibogcSignatureCount);
        summary += " (hook emessi: " + std::to_string(hooksEmitted) + ")";
        if (!libogc.missing.empty() || !libogc.ambiguous.empty()) {
            summary += " (non risolte:";
            for (const auto& k : libogc.missing)   summary += " " + k;
            for (const auto& k : libogc.ambiguous) summary += " " + k + "?";
            summary += ")";
        }
        if (!hooksSkipped.empty()) {
            summary += " (saltati:";
            for (const auto& s : hooksSkipped) summary += " " + s;
            summary += ")";
        }
        out << "    LogConsole(\"" << summary << "\");\n";
    }
    out << "    Log(\"[PHASE] StartRecompiledGame: hook runtime registrati\");\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: preparazione contesto CPU e fiber...\");\n";
    out << "    PPCContext& ctx = g_GameContext;\n";
    out << "    g_Memory.EnsureBootFiber();\n";
    out << "    ctx.Reset();\n";
    out << "    ctx.r[1] = " << (isRetailSdk ? "0x81700000" : "0x87FFF000") << ";\n";
    if (!isRetailSdk) {
        if (detectedR2)  out << "    ctx.r[2] = " << H(detectedR2) << ";\n";
        if (detectedR13) out << "    ctx.r[13] = " << H(detectedR13) << ";\n";
        out << "    ApplyInitialSdaPatches(ctx.r[13]);\n";
    }
    // libogc tuxedo: il boot fiber (thread host principale) puo' essere sospeso da uno switch
    // volontario e ripreso con longjmp. Il setjmp deve stare nel frame di StartRecompiledGame.
    out << "    g_Memory.fiberJmpBufs[g_Memory.bootFiber] = &g_Memory.bootFiberJmp;\n";
    out << "    if (setjmp(g_Memory.bootFiberJmp) == 0) {\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: contesto CPU pronto, avvio crt0...\");\n";
    out << "    Log(\"[NATIVE] Esecuzione crt0 / bootstrap / SYS_Init a " << H(dol.entryPoint) << "\");\n";
    out << "    " << lifter.GetFunctionName(dol.entryPoint) << "(&ctx);\n";
    // crt0 classici (es. cube.dol) terminano con rfi verso _start: la funzione C++
    // ritorna con pc = target rfi. Riprendiamo li' invece di chiudere il gioco.
    out << "    { uint32_t prevResumePc = 0;\n";
    out << "      while (ctx.pc != 0 && ctx.pc != prevResumePc && g_Memory.IsRegisteredFunction(ctx.pc)";
    if (devkitStartAddr != 0 && devkitStartAddr != dol.entryPoint) {
        out << " && ctx.pc != " << H(devkitStartAddr);
    }
    out << ") {\n";
    out << "          prevResumePc = ctx.pc;\n";
    out << "          Log(\"[NATIVE] Ripresa post-rfi a \" + HexStr(ctx.pc));\n";
    out << "          g_Memory.DispatchIndirectBranch(&ctx, ctx.pc);\n";
    out << "      } }\n";
    if (!isRetailSdk) {
        out << "    ApplyArenaHiSdaPatches(ctx.r[13]);\n";
    }
    if (devkitStartAddr != 0 && devkitStartAddr != dol.entryPoint) {
        out << "    ctx.r[1] = 0x87FFF000;\n";
        if (detectedR2)  out << "    ctx.r[2] = " << H(detectedR2) << ";\n";
        if (detectedR13) out << "    ctx.r[13] = " << H(detectedR13) << ";\n";
        out << "    Log(\"[NATIVE] Avvio runtime e main() a " << H(devkitStartAddr) << "\");\n";
        out << "    try {\n";
        out << "        " << lifter.GetFunctionName(devkitStartAddr) << "(&ctx);\n";
        out << "    } catch (const WiiPort::PPCLongJmpException& lj) {\n";
        out << "        LogConsole(\"[LONGJMP] Eccezione PPCLongJmpException non gestita, targetLr=\" + HexStr(lj.targetLr));\n";
        out << "    }\n";
    }
    out << "    } else {\n";
    out << "        Log(\"[FIBER] Boot fiber ripresa: PC=\" + HexStr(g_GameContext.pc) + \" thread=\" + HexStr(g_Memory.activeGuestThread));\n";
    out << "        g_Memory.RunResumedFiberLoop(&g_GameContext);\n";
    out << "    }\n";
    out << "    Log(\"[PHASE] StartRecompiledGame: bootstrap completato, ritorno 0\");\n";
    out << "    return 0;\n";
    out << "}\n";

    // Scrittura del file principale (preambolo + dispatch/init + corpi del chunk 0)
    {
        std::cout << "[PHASE 4/5] Scrittura file principale: " << outputPath << "...\n";
        std::string mainText = out.str();
        std::ofstream mainFile(outputPath);
        if (!mainFile.is_open()) {
            std::cerr << "Impossibile creare il file di output: " << outputPath << "\n";
            return 1;
        }
        mainFile << mainText;
        mainFile.close();
        std::cout << "[OUTPUT] Scritto " << outputPath << " (" << mainText.size() << " byte)\n";
    }

    // File parte: include l'header condiviso (preambolo e prototipi una sola volta) + corpi del chunk.
    if (splitCount > 1) {
        for (size_t c = 1; c < chunks.size(); ++c) {
            std::ostringstream part;
            part << "// Codice generato automaticamente da Wii Universal AOT Recompiler (file parte)\n";
            part << "#include \"" << sharedHeaderName << "\"\n\n";
            for (size_t idx : chunks[c]) part << bodies[idx];
            std::filesystem::path partPath =
                outFs.parent_path() / (outFs.stem().string() + "_" + std::to_string(c) + ".cpp");
            std::string partText = part.str();
            std::ofstream pf(partPath);
            if (!pf.is_open()) {
                std::cerr << "Impossibile creare il file parte: " << partPath.string() << "\n";
                return 1;
            }
            pf << partText;
            pf.close();
            std::cout << "[OUTPUT] Scritto file parte " << partPath.string() << " (" << partText.size() << " byte)\n";
        }
        std::cout << "[LIFTER] Output suddiviso in " << splitCount
                  << " TU per la compilazione parallela su tutti i core.\n";
    }

    std::cout << "[PHASE 5/5] Generazione completata\n";
    std::cout << "[COMPLETATO] Generazione completata con successo in " << outputPath << "!\n";
    return 0;
}
