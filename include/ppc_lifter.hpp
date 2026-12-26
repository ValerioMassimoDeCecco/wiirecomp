#pragma once
#include <string>
#include <vector>
#include <set>
#include <map>
#include <sstream>
#include <iomanip>
#include "wii_types.hpp"
#include "dol_loader.hpp"
#include "ppc_bitops.hpp"
#include "ppc_compat.hpp"
#include "mod_engine.hpp"

namespace WiiPort {

inline std::string RStr(uint32_t reg) {
    return "ctx->r[" + std::to_string(reg) + "]";
}

inline std::string FStr(uint32_t reg) {
    return "ctx->f[" + std::to_string(reg) + "]";
}

// Diagnostica del lifting: rende espliciti nop/padding e istruzioni non supportate,
// che altrimenti resterebbero solo commenti nel C++ generato.
struct LifterDiagnostics {
    size_t instructions = 0;
    size_t nopPadding = 0;
    size_t nopOri = 0;
    size_t isync = 0;
    size_t syncCacheTlbNoops = 0;
    size_t unsupportedTotal = 0;
    std::map<std::string, size_t> unsupported; // etichetta stabile -> occorrenze
};

class PPCLifter {
public:
    const DolExecutable& dol;
    std::set<uint32_t> discoveredFunctions;
    std::set<uint32_t> rfiCallers;
    std::map<uint32_t, std::string> symbolNames;
    uint32_t setjmpAddr = 0;
    uint32_t longjmpAddr = 0;
    LifterDiagnostics diagnostics;

    PPCLifter(const DolExecutable& exec) : dol(exec) {
        if (dol.entryPoint != 0) {
            discoveredFunctions.insert(dol.entryPoint);
        }
    }

    void AddSymbol(uint32_t addr, const std::string& name) {
        symbolNames[addr] = name;
        discoveredFunctions.insert(addr);
    }

    std::string GetFunctionName(uint32_t addr) {
        auto it = symbolNames.find(addr);
        if (it != symbolNames.end()) return it->second;
        std::stringstream ss;
        ss << "Func_0x" << std::uppercase << std::hex << std::setfill('0') << std::setw(8) << addr;
        return ss.str();
    }

    void DiscoverAllFunctions() {
        for (const auto& sec : dol.sections) {
            if (!sec.isText) continue;
            uint32_t firstWord = 0;
            if (dol.ReadInstruction(sec.address, firstWord) && firstWord != 0 && firstWord != 0x4D657472u /* "Metr" */) {
                discoveredFunctions.insert(sec.address);
            }
            for (uint32_t offset = 0; offset + 4 <= sec.size; offset += 4) {
                uint32_t pc = sec.address + offset;
                uint32_t instr = 0;
                if (!dol.ReadInstruction(pc, instr)) continue;

                // Function prologue: stwu r1, -frame(r1) (e preceduto mflr r0 per callback)
                if ((instr & 0xFFFF0000) == 0x94210000) {
                    discoveredFunctions.insert(pc);
                    for (uint32_t back = 4; back <= 8 && pc >= sec.address + back; back += 4) {
                        uint32_t wPrev = 0, wBefore = 0;
                        if (dol.ReadInstruction(pc - back, wPrev) && wPrev == 0x7C0802A6) {
                            if (pc < sec.address + back + 4 ||
                                (dol.ReadInstruction(pc - back - 4, wBefore) &&
                                 (wBefore == 0x4E800020 || wBefore == 0 || ((wBefore >> 26) == 18 && (wBefore & 1) == 0)))) {
                                discoveredFunctions.insert(pc - back);
                            }
                            break;
                        }
                    }
                }

                uint32_t op = (instr >> 26) & 0x3F;
                if (op == 18 && (instr & 1)) { // bl
                    int32_t li = (instr & 0x03FFFFFC);
                    if (li & 0x02000000) li |= 0xFC000000;
                    uint32_t target = (instr & 2) ? li : (pc + li);
                    if (dol.IsCodeAddress(target)) {
                        discoveredFunctions.insert(target);
                    }
                }
            }
        }
        // Scansiona anche le sezioni dati per trovare puntatori a funzioni (vtables, callback)
        for (const auto& sec : dol.sections) {
            if (sec.isText) continue;
            for (uint32_t offset = 0; offset + 4 <= sec.size; offset += 4) {
                uint32_t ptr = ((uint32_t)sec.data[offset] << 24) |
                               ((uint32_t)sec.data[offset+1] << 16) |
                               ((uint32_t)sec.data[offset+2] << 8) |
                               (uint32_t)sec.data[offset+3];
                if ((ptr & 3) == 0 && dol.IsCodeAddress(ptr)) {
                    uint32_t firstInstr = 0;
                    if (dol.ReadInstruction(ptr, firstInstr) && firstInstr != 0) {
                        uint32_t op = (firstInstr >> 26) & 0x3F;
                        bool isEntry = ((firstInstr & 0xFFFF0000) == 0x94210000) || // stwu r1, -frame(r1)
                                       (firstInstr == 0x4E800020) ||                 // blr (empty virtual method)
                                       (firstInstr == 0x7C0802A6) ||                 // mflr r0
                                       (op == 18);                                   // trampoline branch
                        // Riconosci anche funzioni foglia usate come callback (terminano presto con blr senza stwu)
                        if (!isEntry) {
                            uint32_t w = 0;
                            for (uint32_t k = 0; k < 24 && dol.ReadInstruction(ptr + k * 4, w); ++k) {
                                if (w == 0x4E800020) { isEntry = true; break; }
                                if ((w & 0xFFFF0000) == 0x94210000) break;
                            }
                        }
                        if (isEntry) {
                            discoveredFunctions.insert(ptr);
                        }
                    }
                }
            }
        }
        // Scansiona le sezioni codice per coppie lis + addi/ori che costruiscono puntatori a funzioni callback
        for (const auto& sec : dol.sections) {
            if (!sec.isText || sec.size < 8) continue;
            uint32_t secEnd = sec.address + sec.size;
            uint32_t lisVal[32]{};
            bool lisValid[32]{};
            for (uint32_t offset = 0; offset + 4 <= sec.size; offset += 4) {
                uint32_t pc = sec.address + offset;
                uint32_t instr = 0;
                if (!dol.ReadInstruction(pc, instr)) continue;
                uint32_t op = (instr >> 26) & 0x3Fu;
                int rD = (int)((instr >> 21) & 31);
                int rA = (int)((instr >> 16) & 31);
                uint32_t ptr = 0;
                bool formedPtr = false;
                if (op == 14 && rA != 0 && lisValid[rA]) { // addi rD, rA, simm
                    ptr = lisVal[rA] + (uint32_t)(int32_t)(int16_t)(instr & 0xFFFFu);
                    formedPtr = true;
                } else if (op == 24) { // ori rA, rS, uimm (nota: rS e' ai bit 21..25, dest e' rA)
                    if (lisValid[rD]) {
                        ptr = lisVal[rD] | (instr & 0xFFFFu);
                        formedPtr = true;
                    }
                    lisValid[rA] = false;
                }
                if (op == 15 && rA == 0) { // lis rD, simm
                    lisVal[rD] = ((uint32_t)(int32_t)(int16_t)(instr & 0xFFFFu)) << 16;
                    lisValid[rD] = true;
                } else if (op == 14 || op == 15 || op == 32 || op == 34 || op == 40 || op == 42 ||
                           op == 10 || op == 11 || op == 31 || op == 21 || op == 20 || op == 23) {
                    if (op == 32 || op == 34 || op == 40 || op == 42 || op == 14 || op == 15) lisValid[rD] = false;
                    else if (op == 21 || op == 20 || op == 23) lisValid[rA] = false;
                } else if (op == 18 && (instr & 1)) {
                    for (bool& v : lisValid) v = false;
                }
                if (!formedPtr || (ptr & 3u) != 0u || !dol.IsCodeAddress(ptr) || discoveredFunctions.count(ptr)) continue;

                // Trova la sezione .text che contiene ptr
                uint32_t tgtSecStart = 0, tgtSecEnd = 0;
                for (const auto& ts : dol.sections) {
                    if (ts.isText && ptr >= ts.address && ptr < ts.address + ts.size) {
                        tgtSecStart = ts.address;
                        tgtSecEnd = ts.address + ts.size;
                        break;
                    }
                }
                if (tgtSecEnd == 0) continue;

                // Verifica che ptr si trovi esattamente a un confine di funzione
                bool atBoundary = (ptr == tgtSecStart);
                if (!atBoundary) {
                    uint32_t prevInstr = 0;
                    if (dol.ReadInstruction(ptr - 4, prevInstr)) {
                        atBoundary = (prevInstr == 0x4E800020u) ||
                                     (prevInstr == 0x4C000064u) ||
                                     (prevInstr == 0x00000000u) ||
                                     (prevInstr == 0x60000000u) ||
                                     ((prevInstr & 0xFC000003u) == 0x48000000u);
                    }
                }
                if (!atBoundary) continue;

                uint32_t firstInstr = 0;
                if (!dol.ReadInstruction(ptr, firstInstr) || firstInstr == 0u) continue;
                uint32_t fop = (firstInstr >> 26) & 0x3Fu;
                bool isEntry = ((firstInstr & 0xFFFF0000u) == 0x94210000u) ||
                               (firstInstr == 0x4E800020u) ||
                               (firstInstr == 0x7C0802A6u) ||
                               (fop == 18);
                if (!isEntry) {
                    uint32_t w = 0;
                    for (uint32_t k = 0; k < 32 && ptr + k * 4 < tgtSecEnd && dol.ReadInstruction(ptr + k * 4, w); ++k) {
                        if (w == 0u) break;
                        if (k > 0 && (w & 0xFFFF0000u) == 0x94210000u) break;
                        if (w == 0x4E800020u || (w & 0xFC000003u) == 0x48000000u) {
                            isEntry = true;
                            break;
                        }
                    }
                }
                if (!isEntry) continue;

                // Assicurati che nessun ramo nella funzione precedente salti oltre o condizionalmente dentro ptr
                bool jumpedIntoOrPast = false;
                uint32_t scanStart = (ptr > tgtSecStart + 0x600u) ? (ptr - 0x600u) : tgtSecStart;
                for (uint32_t sp = scanStart; sp < ptr; sp += 4) {
                    uint32_t bi = 0;
                    if (!dol.ReadInstruction(sp, bi)) continue;
                    uint32_t bop = (bi >> 26) & 0x3Fu;
                    if (bop != 18 && bop != 16) continue;
                    if (bi & 1u) continue;
                    int32_t disp = (bop == 18) ? (int32_t)(bi & 0x03FFFFFCu) : (int32_t)(bi & 0xFFFCu);
                    if (bop == 18 && (disp & 0x02000000)) disp |= 0xFC000000;
                    if (bop == 16 && (disp & 0x8000)) disp |= 0xFFFF0000;
                    uint32_t btgt = (bi & 2u) ? (uint32_t)disp : (sp + (uint32_t)disp);
                    if ((btgt > ptr && btgt < ptr + 0x400u) || (btgt == ptr && bop == 16)) {
                        jumpedIntoOrPast = true;
                        break;
                    }
                }
                if (!jumpedIntoOrPast) {
                    discoveredFunctions.insert(ptr);
                }
            }
        }
        if (dol.entryPoint != 0) {
            discoveredFunctions.insert(dol.entryPoint);
        }

        // Riconoscimento tail calls (b target preceduto da epilogo stack o stub)
        for (const auto& sec : dol.sections) {
            if (!sec.isText) continue;
            for (uint32_t offset = 0; offset + 4 <= sec.size; offset += 4) {
                uint32_t pc = sec.address + offset;
                uint32_t instr = 0;
                if (!dol.ReadInstruction(pc, instr)) continue;
                uint32_t op = (instr >> 26) & 0x3F;
                if (op == 18 && (instr & 1) == 0) { // b target
                    int32_t li = (instr & 0x03FFFFFC);
                    if (li & 0x02000000) li |= 0xFC000000;
                    uint32_t target = (instr & 2) ? li : (pc + li);
                    if (!dol.IsCodeAddress(target)) continue;

                    uint32_t prev = 0, prev2 = 0;
                    if (pc >= sec.address + 4) dol.ReadInstruction(pc - 4, prev);
                    if (pc >= sec.address + 8) dol.ReadInstruction(pc - 8, prev2);
                    bool isTailCall = false;
                    if ((prev & 0xFFFF0000) == 0x38210000 || (prev2 & 0xFFFF0000) == 0x38210000) isTailCall = true;
                    if (prev == 0x7C0803A6 || prev2 == 0x7C0803A6) isTailCall = true;
                    if (discoveredFunctions.count(pc) || discoveredFunctions.count(pc - 4)) isTailCall = true;
                    // A startup routine may tail-branch immediately before the next entry,
                    // without restoring a stack frame first.
                    if (discoveredFunctions.count(pc + 4)) isTailCall = true;

                    // Un salto all'indietro (target <= pc) e' un tail-call SOLO se il target ha un prologo di funzione (stwu r1 o mflr r0)
                    // altrimenti e' un salto a un epilogo comune o a un loop interno e NON deve spezzare la funzione!
                    if (target <= pc) {
                        uint32_t tw = 0;
                        if (!dol.ReadInstruction(target, tw) ||
                            ((tw & 0xFFFF0000) != 0x94210000 && tw != 0x7C0802A6)) {
                            isTailCall = false;
                        }
                    }

                    if (isTailCall) {
                        discoveredFunctions.insert(target);
                    }
                }
            }
        }

        // Propaga la scoperta delle funzioni attraverso trampolini e salti di coda (es. newlib stubs sbrk, isatty, write)
        bool addedTrampoline = true;
        while (addedTrampoline) {
            addedTrampoline = false;
            for (uint32_t f : discoveredFunctions) {
                uint32_t first = 0;
                if (dol.ReadInstruction(f, first)) {
                    uint32_t op = (first >> 26) & 0x3F;
                    if (op == 18 && (first & 1) == 0) { // b dest
                        int32_t li = (first & 0x03FFFFFC);
                        if (li & 0x02000000) li |= 0xFC000000;
                        uint32_t dest = (first & 2) ? li : (f + li);
                        if (dol.IsCodeAddress(dest)) {
                            if (discoveredFunctions.insert(dest).second) {
                                addedTrampoline = true;
                            }
                        }
                    }
                }
            }
        }

        // Funzioni critiche libogc / devkitPPC esplicite per garantire AOT completo
        const uint32_t criticalFuncs[] = {
            0x80028C54, 0x80028EF4, 0x80029100, 0x80029108, 0x8002911C, 0x8002916C,
            0x800174C0, 0x80017544, 0x8003A084, 0x8003A434, 0x8003BB58, 0x8001FBA4, 0x8001FBBC
        };
        for (uint32_t cf : criticalFuncs) {
            if (dol.IsCodeAddress(cf)) {
                discoveredFunctions.insert(cf);
            }
        }

        // Identifica le funzioni che terminano/cambiano contesto via rfi (es. OSLoadContext) e i loro chiamanti fino a profondita' 3
        rfiCallers.clear();
        std::set<uint32_t> rfiFuncs;
        std::map<uint32_t, std::vector<uint32_t>> revEdges;
        for (auto it = discoveredFunctions.begin(); it != discoveredFunctions.end(); ++it) {
            uint32_t f = *it;
            uint32_t secEnd = 0;
            for (const auto& sec : dol.sections) {
                if (sec.isText && f >= sec.address && f < (sec.address + sec.size)) {
                    secEnd = sec.address + sec.size;
                    break;
                }
            }
            if (secEnd == 0) continue;
            auto nextIt = std::next(it);
            uint32_t fEnd = (nextIt != discoveredFunctions.end() && *nextIt < secEnd) ? *nextIt : secEnd;
            bool hasRfi = false, hasMflr = false;
            for (uint32_t p = f; p < fEnd; p += 4) {
                uint32_t ins = 0;
                if (!dol.ReadInstruction(p, ins)) break;
                if (ins == 0x4C000064u) hasRfi = true;
                if ((ins & 0xFC1FFFFFu) == 0x7C0802A6u) hasMflr = true;
                uint32_t op = (ins >> 26) & 0x3Fu;
                if (op == 18 || op == 16) {
                    int32_t disp = (op == 18) ? (ins & 0x03FFFFFCu) : (ins & 0xFFFCu);
                    if (op == 18 && (disp & 0x02000000)) disp |= 0xFC000000;
                    if (op == 16 && (disp & 0x8000)) disp |= 0xFFFF0000;
                    uint32_t tgt = (ins & 2) ? (uint32_t)disp : (p + disp);
                    if (discoveredFunctions.count(tgt)) revEdges[tgt].push_back(f);
                }
            }
            if (hasRfi && !hasMflr) {
                rfiFuncs.insert(f);
                rfiCallers.insert(f);
            }
        }
        std::vector<uint32_t> frontier(rfiFuncs.begin(), rfiFuncs.end());
        for (int depth = 0; depth < 3 && !frontier.empty(); ++depth) {
            std::vector<uint32_t> nextFrontier;
            for (uint32_t callee : frontier) {
                auto reIt = revEdges.find(callee);
                if (reIt == revEdges.end()) continue;
                for (uint32_t caller : reIt->second) {
                    if (rfiCallers.insert(caller).second) {
                        nextFrontier.push_back(caller);
                    }
                }
            }
            frontier = std::move(nextFrontier);
        }
    }

    std::string LiftFunction(uint32_t funcAddress) {
        std::stringstream out;
        std::string fname = GetFunctionName(funcAddress);

        out << "// Function at " << HexStr(funcAddress) << "\n";
        out << "void " << fname << "(PPCContext* ctx) {\n";
        out << "    ctx->pc = " << HexStr(funcAddress) << ";\n";
        out << "    if (g_ModEngine.ExecutePreHook(" << HexStr(funcAddress) << ", ctx)) return;\n";

        uint32_t secEnd = dol.sections[0].address + dol.sections[0].size;
        for (const auto& sec : dol.sections) {
            if (sec.isText && funcAddress >= sec.address && funcAddress < (sec.address + sec.size)) {
                secEnd = sec.address + sec.size;
                break;
            }
        }
        auto nextIt = discoveredFunctions.upper_bound(funcAddress);
        uint32_t nextFuncAddr = (nextIt != discoveredFunctions.end() && *nextIt < secEnd) ? *nextIt : secEnd;

        // Pass 1: Calcola la fine della funzione
        // Scansiona fino a nextFuncAddr tenendo traccia del massimo salto in avanti
        uint32_t maxBranchTarget = funcAddress;
        uint32_t termPc = 0;
        uint32_t scanPc = funcAddress;
        uint32_t instr = 0;

        while (scanPc < nextFuncAddr && dol.ReadInstruction(scanPc, instr)) {
            uint32_t op = (instr >> 26) & 0x3F;
            if (op == 18 || op == 16) {
                int32_t target = 0;
                if (op == 18) {
                    int32_t li = (instr & 0x03FFFFFC);
                    if (li & 0x02000000) li |= 0xFC000000;
                    target = (instr & 2) ? li : (scanPc + li);
                } else {
                    int32_t bd = (instr & 0xFFFC);
                    if (bd & 0x8000) bd |= 0xFFFF0000;
                    target = (instr & 2) ? bd : (scanPc + bd);
                }
                if (target >= (int32_t)funcAddress && target < (int32_t)nextFuncAddr) {
                    if ((uint32_t)target > maxBranchTarget) {
                        maxBranchTarget = (uint32_t)target;
                    }
                }
            }

            bool isTerminator = (instr == 0x4E800020) || (instr == 0x4E800420) || (instr == 0x4C000064) || (op == 18 && !(instr & 1)) || (instr == 0x7FE00008);
            if (isTerminator && scanPc >= maxBranchTarget) {
                // Se tutte le istruzioni rimanenti prima di nextFuncAddr sono padding (0 o nop), possiamo terminare qui
                bool allPad = true;
                for (uint32_t p = scanPc + 4; p < nextFuncAddr; p += 4) {
                    uint32_t pw = 0;
                    if (dol.ReadInstruction(p, pw) && pw != 0x00000000 && pw != 0x60000000) {
                        allPad = false;
                        break;
                    }
                }
                if (allPad) {
                    termPc = scanPc + 4;
                    break;
                }
            }
            scanPc += 4;
        }

        uint32_t funcEnd = (termPc != 0) ? termPc : nextFuncAddr;

        // Identifica etichette interne strettamente dentro [funcAddress, funcEnd)
        std::set<uint32_t> internalLabels;
        std::vector<uint32_t> setjmpRetAddrs;
        bool hasCtrBranch = false;
        scanPc = funcAddress;
        while (scanPc < funcEnd && dol.ReadInstruction(scanPc, instr)) {
            uint32_t op = (instr >> 26) & 0x3F;
            if (op == 19 && ((instr >> 1) & 0x3FF) == 528) hasCtrBranch = true; // bctr/bcctr/bctrl
            if (op == 18 || op == 16) {
                int32_t target = 0;
                if (op == 18) {
                    int32_t li = (instr & 0x03FFFFFC);
                    if (li & 0x02000000) li |= 0xFC000000;
                    target = (instr & 2) ? li : (scanPc + li);
                } else {
                    int32_t bd = (instr & 0xFFFC);
                    if (bd & 0x8000) bd |= 0xFFFF0000;
                    target = (instr & 2) ? bd : (scanPc + bd);
                }
                if (target >= (int32_t)funcAddress && target < (int32_t)funcEnd) {
                    internalLabels.insert(target);
                }
                if (setjmpAddr != 0 && op == 18 && (instr & 1) && (uint32_t)target == setjmpAddr) {
                    uint32_t retAddr = scanPc + 4;
                    if (retAddr < funcEnd) {
                        internalLabels.insert(retAddr);
                        setjmpRetAddrs.push_back(retAddr);
                    }
                }
            }
            scanPc += 4;
        }

        // Jump table via bctr/bctrl: i target sono spesso raggiungibili solo dal CTR e
        // stanno subito dopo un terminatore (b/blr/rfi/bctr). Senza label cadono nel
        // default dello switch bctr -> interprete fallback per tutto il resto del guest.
        if (hasCtrBranch) {
            scanPc = funcAddress;
            while (scanPc < funcEnd && dol.ReadInstruction(scanPc, instr)) {
                uint32_t op = (instr >> 26) & 0x3F;
                uint32_t xo = (instr >> 1) & 0x3FF;
                bool terminator = (op == 18 && !(instr & 1)) ||
                                  (op == 19 && xo == 528) ||
                                  (op == 19 && xo == 16 && !(instr & 1) && (((instr >> 21) & 0x1F) & 0x14) == 0x14) ||
                                  instr == 0x4C000064;
                if (terminator && scanPc + 4 < funcEnd) internalLabels.insert(scanPc + 4);
                scanPc += 4;
            }
        }

        const bool hasSetjmp = !setjmpRetAddrs.empty();
        const bool isLongjmpFn = (longjmpAddr != 0 && funcAddress == longjmpAddr);
        if (hasSetjmp) {
            out << "    try {\n";
        }

        const bool inRfiCaller = (rfiCallers.count(funcAddress) != 0);

        // __OSSwitchContext restores LR and r1 from another OSContext before blr.
        const uint32_t switchPrefix[] = {0x7C0004AC, 0x4C00012C, 0x38000010};
        bool isContextSwitch = true;
        for (size_t i = 0; i < 3; ++i) {
            uint32_t w = 0;
            if (!dol.ReadInstruction(funcAddress + (uint32_t)i * 4, w) || w != switchPrefix[i]) isContextSwitch = false;
        }
        uint32_t saveSp = 0, loadSp = 0;
        isContextSwitch = isContextSwitch && dol.ReadInstruction(funcAddress + 16, saveSp) &&
            dol.ReadInstruction(funcAddress + 20, loadSp) && saveSp == 0x90230010 && loadSp == 0x80240010;

        // Pass 2: Generazione del corpo C++
        uint32_t pc = funcAddress;
        uint32_t lastInstr = 0;
        while (pc < funcEnd && dol.ReadInstruction(pc, instr)) {
            if (internalLabels.count(pc)) {
                out << "loc_0x" << std::hex << pc << ":\n";
            }

            std::string stmt = LiftInstruction(instr, pc, internalLabels, inRfiCaller);
            if (isContextSwitch && instr == 0x4E800020) out << "    g_Memory.SwitchGuestContext(ctx);\n";
            if (isLongjmpFn) {
                size_t pos = stmt.find("return;");
                if (pos != std::string::npos) {
                    stmt.replace(pos, 7, "throw WiiPort::PPCLongJmpException{ctx->lr};");
                }
            }
            out << "    /* " << HexStr(pc) << ": " << HexStr(instr) << " */ "
                << stmt << "\n";

            lastInstr = instr;
            pc += 4;
        }

        // Se la funzione è terminata raggiungendo funcEnd (nextFuncAddr) senza una terminazione esplicita (blr o b uncond),
        // allora in assembly si tratta di un fallthrough naturale verso la funzione successiva!
        if (termPc == 0 && nextFuncAddr != 0 && dol.IsCodeAddress(nextFuncAddr)) {
            uint32_t lastOp = (lastInstr >> 26) & 0x3F;
            // Considera terminatore anche bl (op 18 con LK=1): funzioni come Func_0x800A5CCC
            // finiscono con una chiamata a __PPCContextJump e non devono cadere nella funzione
            // successiva (nessuna chiamata bogus a Func_0x800A5D08).
            bool isTerminator = (lastInstr == 0x4E800020) || (lastInstr == 0x4E800420) || (lastInstr == 0x4C000064) || (lastOp == 18) || (lastInstr == 0x7FE00008);
            if (!isTerminator) {
                if (isLongjmpFn) {
                    out << "    throw WiiPort::PPCLongJmpException{ctx->lr};\n";
                } else {
                    out << "    " << GetFunctionName(nextFuncAddr) << "(ctx); return;\n";
                }
            }
        }

        if (hasSetjmp) {
            out << "    } catch (const WiiPort::PPCLongJmpException& __lj) {\n";
            for (uint32_t ra : setjmpRetAddrs) {
                std::stringstream rss;
                rss << std::hex << ra;
                out << "        if (__lj.targetLr == " << HexStr(ra) << ") goto loc_0x" << rss.str() << ";\n";
            }
            out << "        throw;\n";
            out << "    }\n";
        }

        out << "}\n\n";
        return out.str();
    }

private:
    void RecordUnsupported(const std::string& label) {
        ++diagnostics.unsupportedTotal;
        ++diagnostics.unsupported[label];
    }

    std::string LiftInstruction(uint32_t instr, uint32_t pc, const std::set<uint32_t>& internalLabels, bool inRfiCaller = false) {
        ++diagnostics.instructions;
        uint32_t op = (instr >> 26) & 0x3F;
        uint32_t rD = (instr >> 21) & 0x1F;
        uint32_t rA = (instr >> 16) & 0x1F;
        uint32_t rB = (instr >> 11) & 0x1F;
        int16_t simm = (int16_t)(instr & 0xFFFF);
        uint16_t uimm = (uint16_t)(instr & 0xFFFF);
        uint32_t xo10 = (instr >> 1) & 0x3FF;
        bool rc = (instr & 1);

        std::string s;

        switch (op) {
            case 0: { // nop / zero padding
                ++diagnostics.nopPadding;
                s = "/* nop / padding */;";
                break;
            }
            case 3: { // twi
                uint32_t to = (instr >> 21) & 0x1F;
                s = "if (PPC_CheckTrap(" + std::to_string(to) + ", (int32_t)" + RStr(rA) + ", " + std::to_string((int32_t)simm) + ")) return;";
                break;
            }
            case 4: { // paired-single arithmetic, merge, and indexed psq ops
                uint32_t xo5 = (instr >> 1) & 0x1F;
                uint32_t xo6 = (instr >> 1) & 0x3F;
                uint32_t xo10 = (instr >> 1) & 0x3FF;
                uint32_t fD = (instr >> 21) & 0x1F;
                uint32_t fA = (instr >> 16) & 0x1F;
                uint32_t fB = (instr >> 11) & 0x1F;
                uint32_t fC = (instr >> 6) & 0x1F;
                // X-form (match exact xo10 / xo6 first so they never collide with A-form xo5)
                if (xo6 == 6 || xo6 == 38) { // psq_lx / psq_lux
                    bool w = (instr >> 10) & 1;
                    uint32_t gqrIdx = (instr >> 7) & 7;
                    std::string ea = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                    if (xo6 == 38) {
                        s = "{ uint32_t ea = " + ea + "; DequantizeLoad(ctx, " + std::to_string(fD) + ", ea, " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + "); " + RStr(rA) + " = ea; }";
                    } else {
                        s = "DequantizeLoad(ctx, " + std::to_string(fD) + ", " + ea + ", " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + ");";
                    }
                } else if (xo6 == 7 || xo6 == 39) { // psq_stx / psq_stux
                    bool w = (instr >> 10) & 1;
                    uint32_t gqrIdx = (instr >> 7) & 7;
                    std::string ea = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                    if (xo6 == 39) {
                        s = "{ uint32_t ea = " + ea + "; QuantizeStore(ctx, " + std::to_string(fD) + ", ea, " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + "); " + RStr(rA) + " = ea; }";
                    } else {
                        s = "QuantizeStore(ctx, " + std::to_string(fD) + ", " + ea + ", " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + ");";
                    }
                } else if (xo10 == 0 || xo10 == 32) { // ps_cmpu0 / ps_cmpo0
                    uint32_t crfD = (instr >> 23) & 7;
                    s = "{ float a = " + FStr(fA) + ".ps[0], b = " + FStr(fB) + ".ps[0]; uint32_t c = (a < b) ? 8 : ((a > b) ? 4 : ((a == b) ? 2 : 1)); ctx->SetCRField(" + std::to_string(crfD) + ", c); }";
                } else if (xo10 == 64 || xo10 == 96) { // ps_cmpu1 / ps_cmpo1
                    uint32_t crfD = (instr >> 23) & 7;
                    s = "{ float a = " + FStr(fA) + ".ps[1], b = " + FStr(fB) + ".ps[1]; uint32_t c = (a < b) ? 8 : ((a > b) ? 4 : ((a == b) ? 2 : 1)); ctx->SetCRField(" + std::to_string(crfD) + ", c); }";
                } else if (xo10 == 72) { // ps_mr
                    s = FStr(fD) + " = " + FStr(fB) + ";";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 40) { // ps_neg
                    s = FStr(fD) + ".ps[0] = -" + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = -" + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0];";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 264) { // ps_abs
                    s = FStr(fD) + ".ps[0] = std::abs(" + FStr(fB) + ".ps[0]); " + FStr(fD) + ".ps[1] = std::abs(" + FStr(fB) + ".ps[1]); " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0];";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 136) { // ps_nabs
                    s = FStr(fD) + ".ps[0] = -std::abs(" + FStr(fB) + ".ps[0]); " + FStr(fD) + ".ps[1] = -std::abs(" + FStr(fB) + ".ps[1]); " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0];";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 528) { // ps_merge00
                    s = "{ float p0 = " + FStr(fA) + ".ps[0], p1 = " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[0] = p0; " + FStr(fD) + ".ps[1] = p1; " + FStr(fD) + ".d = (double)p0; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 560) { // ps_merge01
                    s = "{ float p0 = " + FStr(fA) + ".ps[0], p1 = " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".ps[0] = p0; " + FStr(fD) + ".ps[1] = p1; " + FStr(fD) + ".d = (double)p0; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 592) { // ps_merge10
                    s = "{ float p0 = " + FStr(fA) + ".ps[1], p1 = " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[0] = p0; " + FStr(fD) + ".ps[1] = p1; " + FStr(fD) + ".d = (double)p0; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 624) { // ps_merge11
                    s = "{ float p0 = " + FStr(fA) + ".ps[1], p1 = " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".ps[0] = p0; " + FStr(fD) + ".ps[1] = p1; " + FStr(fD) + ".d = (double)p0; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo10 == 1014) { // dcbz_l
                    std::string ea = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                    s = "PPC_Dcbz(" + ea + ");";
                // A-form (5-bit XO)
                } else if (xo5 == 10) { // ps_sum0
                    s = "{ float p0 = " + FStr(fA) + ".ps[0] + " + FStr(fB) + ".ps[1]; float p1 = " + FStr(fC) + ".ps[1]; " + FStr(fD) + ".ps[0] = p0; " + FStr(fD) + ".ps[1] = p1; " + FStr(fD) + ".d = (double)p0; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 11) { // ps_sum1
                    s = "{ float p0 = " + FStr(fC) + ".ps[0]; float p1 = " + FStr(fA) + ".ps[0] + " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".ps[0] = p0; " + FStr(fD) + ".ps[1] = p1; " + FStr(fD) + ".d = (double)p0; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 12) { // ps_muls0
                    s = "{ float s0 = " + FStr(fC) + ".ps[0]; " + FStr(fD) + ".ps[0] = " + FStr(fA) + ".ps[0] * s0; " + FStr(fD) + ".ps[1] = " + FStr(fA) + ".ps[1] * s0; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 13) { // ps_muls1
                    s = "{ float s1 = " + FStr(fC) + ".ps[1]; " + FStr(fD) + ".ps[0] = " + FStr(fA) + ".ps[0] * s1; " + FStr(fD) + ".ps[1] = " + FStr(fA) + ".ps[1] * s1; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 14) { // ps_madds0
                    s = "{ float s0 = " + FStr(fC) + ".ps[0]; " + FStr(fD) + ".ps[0] = (" + FStr(fA) + ".ps[0] * s0) + " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = (" + FStr(fA) + ".ps[1] * s0) + " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 15) { // ps_madds1
                    s = "{ float s1 = " + FStr(fC) + ".ps[1]; " + FStr(fD) + ".ps[0] = (" + FStr(fA) + ".ps[0] * s1) + " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = (" + FStr(fA) + ".ps[1] * s1) + " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 18) { // ps_div
                    s = "{ " + FStr(fD) + ".ps[0] = " + FStr(fA) + ".ps[0] / " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = " + FStr(fA) + ".ps[1] / " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 20) { // ps_sub
                    s = "{ " + FStr(fD) + ".ps[0] = " + FStr(fA) + ".ps[0] - " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = " + FStr(fA) + ".ps[1] - " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 21) { // ps_add
                    s = "{ " + FStr(fD) + ".ps[0] = " + FStr(fA) + ".ps[0] + " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = " + FStr(fA) + ".ps[1] + " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 23) { // ps_sel
                    s = "{ " + FStr(fD) + ".ps[0] = (" + FStr(fA) + ".ps[0] >= 0.0f) ? " + FStr(fC) + ".ps[0] : " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = (" + FStr(fA) + ".ps[1] >= 0.0f) ? " + FStr(fC) + ".ps[1] : " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 24) { // ps_res
                    s = "{ " + FStr(fD) + ".ps[0] = 1.0f / " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = 1.0f / " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 25) { // ps_mul
                    s = "{ " + FStr(fD) + ".ps[0] = " + FStr(fA) + ".ps[0] * " + FStr(fC) + ".ps[0]; " + FStr(fD) + ".ps[1] = " + FStr(fA) + ".ps[1] * " + FStr(fC) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 26) { // ps_rsqrte
                    s = "{ " + FStr(fD) + ".ps[0] = 1.0f / std::sqrt(" + FStr(fB) + ".ps[0]); " + FStr(fD) + ".ps[1] = 1.0f / std::sqrt(" + FStr(fB) + ".ps[1]); " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 28) { // ps_msub
                    s = "{ " + FStr(fD) + ".ps[0] = (" + FStr(fA) + ".ps[0] * " + FStr(fC) + ".ps[0]) - " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = (" + FStr(fA) + ".ps[1] * " + FStr(fC) + ".ps[1]) - " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 29) { // ps_madd
                    s = "{ " + FStr(fD) + ".ps[0] = (" + FStr(fA) + ".ps[0] * " + FStr(fC) + ".ps[0]) + " + FStr(fB) + ".ps[0]; " + FStr(fD) + ".ps[1] = (" + FStr(fA) + ".ps[1] * " + FStr(fC) + ".ps[1]) + " + FStr(fB) + ".ps[1]; " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 30) { // ps_nmsub
                    s = "{ " + FStr(fD) + ".ps[0] = -((" + FStr(fA) + ".ps[0] * " + FStr(fC) + ".ps[0]) - " + FStr(fB) + ".ps[0]); " + FStr(fD) + ".ps[1] = -((" + FStr(fA) + ".ps[1] * " + FStr(fC) + ".ps[1]) - " + FStr(fB) + ".ps[1]); " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else if (xo5 == 31) { // ps_nmadd
                    s = "{ " + FStr(fD) + ".ps[0] = -((" + FStr(fA) + ".ps[0] * " + FStr(fC) + ".ps[0]) + " + FStr(fB) + ".ps[0]); " + FStr(fD) + ".ps[1] = -((" + FStr(fA) + ".ps[1] * " + FStr(fC) + ".ps[1]) + " + FStr(fB) + ".ps[1]); " + FStr(fD) + ".d = (double)" + FStr(fD) + ".ps[0]; }";
                    if (rc) s += " UpdateCR1(ctx);";
                } else {
                    RecordUnsupported("Op4 XO " + std::to_string(xo10) + " (xo5 " + std::to_string(xo5) + ")");
                    s = "/* Op4 XO: " + std::to_string(xo10) + " (xo5: " + std::to_string(xo5) + ") */;";
                }
                break;
            }
            case 17: { // sc (system call)
                s = "PPC_SystemCall(ctx, " + HexStr(pc + 4) + ");";
                break;
            }
            case 14: { // addi / li
                if (rA == 0) s = RStr(rD) + " = " + std::to_string((int32_t)simm) + ";";
                else s = RStr(rD) + " = " + RStr(rA) + " + " + std::to_string((int32_t)simm) + ";";
                break;
            }
            case 15: { // addis / lis
                uint32_t uval = (uint32_t)uimm << 16;
                if (rA == 0) s = RStr(rD) + " = " + HexStr(uval) + ";";
                else s = RStr(rD) + " = " + RStr(rA) + " + " + HexStr(uval) + ";";
                break;
            }
            case 24: { // ori
                if (rA == 0 && rD == 0 && uimm == 0) {
                    ++diagnostics.nopOri;
                    s = "/* nop */;";
                } else s = RStr(rA) + " = " + RStr(rD) + " | " + HexStr(uimm) + ";";
                break;
            }
            case 25: { // oris
                uint32_t uval = (uint32_t)uimm << 16;
                s = RStr(rA) + " = " + RStr(rD) + " | " + HexStr(uval) + ";";
                break;
            }
            case 26: { // xori
                s = RStr(rA) + " = " + RStr(rD) + " ^ " + HexStr(uimm) + ";";
                break;
            }
            case 28: { // andi.
                s = RStr(rA) + " = " + RStr(rD) + " & " + HexStr(uimm) + "; UpdateCR0(ctx, " + RStr(rA) + ");";
                break;
            }
            case 10: { // cmpli
                uint32_t crfD = (instr >> 23) & 7;
                s = "UpdateCRFieldLogical(ctx, " + std::to_string(crfD) + ", " + RStr(rA) + ", " + HexStr(uimm) + ");";
                break;
            }
            case 11: { // cmpi
                uint32_t crfD = (instr >> 23) & 7;
                s = "UpdateCRField(ctx, " + std::to_string(crfD) + ", (int32_t)" + RStr(rA) + ", " + std::to_string((int32_t)simm) + ");";
                break;
            }
            case 12: { // addic (sempre usa rA, aggiorna XER[CA])
                s = "{ uint64_t res = (uint64_t)" + RStr(rA) + " + (uint64_t)(uint32_t)(int32_t)" + std::to_string((int32_t)simm) + "; ctx->xer = (ctx->xer & ~0x20000000u) | ((res >> 32) ? 0x20000000u : 0); " + RStr(rD) + " = (uint32_t)res; }";
                break;
            }
            case 13: { // addic. (sempre usa rA, aggiorna XER[CA] e CR0)
                s = "{ uint64_t res = (uint64_t)" + RStr(rA) + " + (uint64_t)(uint32_t)(int32_t)" + std::to_string((int32_t)simm) + "; ctx->xer = (ctx->xer & ~0x20000000u) | ((res >> 32) ? 0x20000000u : 0); " + RStr(rD) + " = (uint32_t)res; UpdateCR0(ctx, " + RStr(rD) + "); }";
                break;
            }
            case 27: { // xoris
                s = RStr(rA) + " = " + RStr(rD) + " ^ " + HexStr((uint32_t)uimm << 16) + ";";
                break;
            }
            case 29: { // andis.
                s = RStr(rA) + " = " + RStr(rD) + " & " + HexStr((uint32_t)uimm << 16) + "; UpdateCR0(ctx, " + RStr(rA) + ");";
                break;
            }
            case 7: { // mulli
                s = RStr(rD) + " = (uint32_t)((int32_t)" + RStr(rA) + " * " + std::to_string((int32_t)simm) + ");";
                break;
            }
            case 8: { // subfic (aggiorna XER[CA])
                s = "{ uint64_t res = (uint64_t)(uint32_t)(~" + RStr(rA) + ") + (uint64_t)(uint32_t)(int32_t)" + std::to_string((int32_t)simm) + " + 1ull; ctx->xer = (ctx->xer & ~0x20000000u) | ((res >> 32) ? 0x20000000u : 0); " + RStr(rD) + " = (uint32_t)res; }";
                break;
            }
            case 21: { // rlwinm
                uint32_t sh = (instr >> 11) & 0x1F;
                uint32_t mb = (instr >> 6)  & 0x1F;
                uint32_t me = (instr >> 1)  & 0x1F;
                s = RStr(rA) + " = PPC_rlwinm(" + RStr(rD) + ", " + std::to_string(sh) + ", " + std::to_string(mb) + ", " + std::to_string(me) + ");";
                if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                break;
            }
            case 20: { // rlwimi
                uint32_t sh = (instr >> 11) & 0x1F;
                uint32_t mb = (instr >> 6)  & 0x1F;
                uint32_t me = (instr >> 1)  & 0x1F;
                s = RStr(rA) + " = PPC_rlwimi(" + RStr(rA) + ", " + RStr(rD) + ", " + std::to_string(sh) + ", " + std::to_string(mb) + ", " + std::to_string(me) + ");";
                if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                break;
            }
            case 23: { // rlwnm
                uint32_t mb = (instr >> 6)  & 0x1F;
                uint32_t me = (instr >> 1)  & 0x1F;
                s = RStr(rA) + " = PPC_rlwinm(" + RStr(rD) + ", " + RStr(rB) + " & 31, " + std::to_string(mb) + ", " + std::to_string(me) + ");";
                if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                break;
            }
            case 32: { // lwz
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = RStr(rD) + " = g_Memory.Read32(" + addr + ");";
                break;
            }
            case 33: { // lwzu
                s = RStr(rA) + " += " + std::to_string((int32_t)simm) + "; " + RStr(rD) + " = g_Memory.Read32(" + RStr(rA) + ");";
                break;
            }
            case 36: { // stw
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "g_Memory.Write32(" + addr + ", " + RStr(rD) + ");";
                break;
            }
            case 37: { // stwu
                s = "{ uint32_t val = " + RStr(rD) + "; " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; g_Memory.Write32(" + RStr(rA) + ", val); }";
                break;
            }
            case 34: { // lbz
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = RStr(rD) + " = g_Memory.Read8(" + addr + ");";
                break;
            }
            case 35: { // lbzu
                s = RStr(rA) + " += " + std::to_string((int32_t)simm) + "; " + RStr(rD) + " = g_Memory.Read8(" + RStr(rA) + ");";
                break;
            }
            case 38: { // stb
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "g_Memory.Write8(" + addr + ", (uint8_t)" + RStr(rD) + ");";
                break;
            }
            case 39: { // stbu
                s = "{ uint8_t val = (uint8_t)" + RStr(rD) + "; " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; g_Memory.Write8(" + RStr(rA) + ", val); }";
                break;
            }
            case 40: { // lhz
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = RStr(rD) + " = g_Memory.Read16(" + addr + ");";
                break;
            }
            case 41: { // lhzu
                s = RStr(rA) + " += " + std::to_string((int32_t)simm) + "; " + RStr(rD) + " = g_Memory.Read16(" + RStr(rA) + ");";
                break;
            }
            case 42: { // lha
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = RStr(rD) + " = (uint32_t)(int32_t)(int16_t)g_Memory.Read16(" + addr + ");";
                break;
            }
            case 43: { // lhau
                s = RStr(rA) + " += " + std::to_string((int32_t)simm) + "; " + RStr(rD) + " = (uint32_t)(int32_t)(int16_t)g_Memory.Read16(" + RStr(rA) + ");";
                break;
            }
            case 44: { // sth
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "g_Memory.Write16(" + addr + ", (uint16_t)" + RStr(rD) + ");";
                break;
            }
            case 45: { // sthu
                s = "{ uint16_t val = (uint16_t)" + RStr(rD) + "; " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; g_Memory.Write16(" + RStr(rA) + ", val); }";
                break;
            }
            case 46: { // lmw
                s = "";
                for (uint32_t reg = rD; reg < 32; ++reg) {
                    std::string addr = (rA == 0) ? std::to_string((int32_t)simm + (reg - rD) * 4) : (RStr(rA) + " + " + std::to_string((int32_t)simm + (reg - rD) * 4));
                    s += RStr(reg) + " = g_Memory.Read32(" + addr + "); ";
                }
                break;
            }
            case 47: { // stmw
                s = "";
                for (uint32_t reg = rD; reg < 32; ++reg) {
                    std::string addr = (rA == 0) ? std::to_string((int32_t)simm + (reg - rD) * 4) : (RStr(rA) + " + " + std::to_string((int32_t)simm + (reg - rD) * 4));
                    s += "g_Memory.Write32(" + addr + ", " + RStr(reg) + "); ";
                }
                break;
            }
            case 48: { // lfs
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "{ uint32_t u = g_Memory.Read32(" + addr + "); float f; std::memcpy(&f, &u, 4); " + FStr(rD) + ".d = (double)f; " + FStr(rD) + ".ps[0] = f; " + FStr(rD) + ".ps[1] = f; }";
                break;
            }
            case 49: { // lfsu
                s = "{ " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; uint32_t u = g_Memory.Read32(" + RStr(rA) + "); float f; std::memcpy(&f, &u, 4); " + FStr(rD) + ".d = (double)f; " + FStr(rD) + ".ps[0] = f; " + FStr(rD) + ".ps[1] = f; }";
                break;
            }
            case 50: { // lfd
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "{ uint64_t hi = g_Memory.Read32(" + addr + "); uint64_t lo = g_Memory.Read32(" + addr + " + 4); " + FStr(rD) + ".u64 = (hi << 32) | lo; " + FStr(rD) + ".ps[0] = (float)" + FStr(rD) + ".d; " + FStr(rD) + ".ps[1] = " + FStr(rD) + ".ps[0]; }";
                break;
            }
            case 51: { // lfdu
                s = "{ " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; uint64_t hi = g_Memory.Read32(" + RStr(rA) + "); uint64_t lo = g_Memory.Read32(" + RStr(rA) + " + 4); " + FStr(rD) + ".u64 = (hi << 32) | lo; " + FStr(rD) + ".ps[0] = (float)" + FStr(rD) + ".d; " + FStr(rD) + ".ps[1] = " + FStr(rD) + ".ps[0]; }";
                break;
            }
            case 52: { // stfs
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "{ float f = (float)" + FStr(rD) + ".d; uint32_t u; std::memcpy(&u, &f, 4); g_Memory.Write32(" + addr + ", u); }";
                break;
            }
            case 53: { // stfsu
                s = "{ float f = (float)" + FStr(rD) + ".d; uint32_t u; std::memcpy(&u, &f, 4); " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; g_Memory.Write32(" + RStr(rA) + ", u); }";
                break;
            }
            case 54: { // stfd
                std::string addr = (rA == 0) ? std::to_string((int32_t)simm) : (RStr(rA) + " + " + std::to_string((int32_t)simm));
                s = "{ g_Memory.Write32(" + addr + ", (uint32_t)(" + FStr(rD) + ".u64 >> 32)); g_Memory.Write32(" + addr + " + 4, (uint32_t)" + FStr(rD) + ".u64); }";
                break;
            }
            case 55: { // stfdu
                s = "{ " + RStr(rA) + " += " + std::to_string((int32_t)simm) + "; g_Memory.Write32(" + RStr(rA) + ", (uint32_t)(" + FStr(rD) + ".u64 >> 32)); g_Memory.Write32(" + RStr(rA) + " + 4, (uint32_t)" + FStr(rD) + ".u64); }";
                break;
            }
            case 56: { // psq_l
                bool w = (instr >> 15) & 1;
                uint32_t gqrIdx = (instr >> 12) & 7;
                int16_t d = (int16_t)(instr & 0xFFF);
                if (d & 0x800) d |= 0xF000;
                std::string addr = (rA == 0) ? std::to_string((int32_t)d) : (RStr(rA) + " + " + std::to_string((int32_t)d));
                s = "DequantizeLoad(ctx, " + std::to_string(rD) + ", " + addr + ", " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + ");";
                break;
            }
            case 57: { // psq_lu
                bool w = (instr >> 15) & 1;
                uint32_t gqrIdx = (instr >> 12) & 7;
                int16_t d = (int16_t)(instr & 0xFFF);
                if (d & 0x800) d |= 0xF000;
                s = "{ " + RStr(rA) + " += " + std::to_string((int32_t)d) + "; DequantizeLoad(ctx, " + std::to_string(rD) + ", " + RStr(rA) + ", " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + "); }";
                break;
            }
            case 60: { // psq_st
                bool w = (instr >> 15) & 1;
                uint32_t gqrIdx = (instr >> 12) & 7;
                int16_t d = (int16_t)(instr & 0xFFF);
                if (d & 0x800) d |= 0xF000;
                std::string addr = (rA == 0) ? std::to_string((int32_t)d) : (RStr(rA) + " + " + std::to_string((int32_t)d));
                s = "QuantizeStore(ctx, " + std::to_string(rD) + ", " + addr + ", " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + ");";
                break;
            }
            case 61: { // psq_stu
                bool w = (instr >> 15) & 1;
                uint32_t gqrIdx = (instr >> 12) & 7;
                int16_t d = (int16_t)(instr & 0xFFF);
                if (d & 0x800) d |= 0xF000;
                s = "{ " + RStr(rA) + " += " + std::to_string((int32_t)d) + "; QuantizeStore(ctx, " + std::to_string(rD) + ", " + RStr(rA) + ", " + (w ? "true" : "false") + ", " + std::to_string(gqrIdx) + "); }";
                break;
            }
            case 18: { // b, bl, ba, bla
                bool lk = instr & 1;
                int32_t li = (instr & 0x03FFFFFC);
                if (li & 0x02000000) li |= 0xFC000000;
                uint32_t target = (instr & 2) ? li : (pc + li);

                if (lk) {
                    s = "ctx->lr = " + HexStr(pc + 4) + "; ";
                    // This variant expects a precomputed fallback in r4. The 64-bit
                    // caller passes the low word instead, so compute its leading zeros.
                    if (IsIncompleteClz64Call(pc, target, [this](uint32_t a, uint32_t& w) { return dol.ReadInstruction(a, w); })) {
                        s += "{ UpdateCRField(ctx, 0, (int32_t)ctx->r[3], 0); ctx->r[3] = CountLeadingZeros64(ctx->r[3], ctx->r[4]); }";
                    } else if (discoveredFunctions.count(target)) {
                        s += GetFunctionName(target) + "(ctx);";
                    } else {
                        s += "g_Memory.DispatchIndirectBranch(ctx, " + HexStr(target) + ");";
                    }
                    if (inRfiCaller) {
                        s += " if (g_Memory.ShouldUnwindRfi(ctx)) return;";
                    }
                } else {
                    if (internalLabels.count(target)) {
                        if (target == pc) {
                            // `b .`: ciclo infinito del guest (thread idle). Va ceduto il turno
                            // al runtime, altrimenti gli IRQ non vengono mai consegnati.
                            std::stringstream ss;
                            ss << "if (g_Memory.GuestSelfLoopYield(ctx, " << HexStr(pc) << ")) return; goto loc_0x" << std::hex << target << ";";
                            s = ss.str();
                        } else {
                            std::stringstream lss;
                            lss << "goto loc_0x" << std::hex << target << ";";
                            s = lss.str();
                        }
                    } else if (discoveredFunctions.count(target)) {
                        s = GetFunctionName(target) + "(ctx); return;";
                    } else {
                        s = "g_Memory.DispatchIndirectBranch(ctx, " + HexStr(target) + "); return;";
                    }
                }
                break;
            }
            case 16: { // bc, bcl, etc.
                bool lk = instr & 1;
                uint32_t bo = (instr >> 21) & 0x1F;
                uint32_t bi = (instr >> 16) & 0x1F;
                int32_t bd = (instr & 0xFFFC);
                if (bd & 0x8000) bd |= 0xFFFF0000;
                uint32_t target = (instr & 2) ? bd : (pc + bd);

                bool unconditional = ((bo & 0x14) == 0x14);

                std::stringstream ss;
                if (!unconditional) {
                    ss << "if (EvaluateCondition(ctx, " << bo << ", " << bi << ")) ";
                }

                if (lk) {
                    if (target == pc + 4) {
                        ss << "ctx->lr = " << HexStr(pc + 4) << ";";
                    } else if (internalLabels.count(target)) {
                        ss << "{ ctx->lr = " << HexStr(pc + 4) << "; goto loc_0x" << std::hex << target << "; }";
                    } else if (discoveredFunctions.count(target)) {
                        ss << "{ ctx->lr = " << HexStr(pc + 4) << "; " << GetFunctionName(target) << "(ctx);" << (inRfiCaller ? " if (g_Memory.ShouldUnwindRfi(ctx)) return;" : "") << " }";
                    } else {
                        ss << "{ ctx->lr = " << HexStr(pc + 4) << "; g_Memory.DispatchIndirectBranch(ctx, " << HexStr(target) << ");" << (inRfiCaller ? " if (g_Memory.ShouldUnwindRfi(ctx)) return;" : "") << " }";
                    }
                } else {
                    if (internalLabels.count(target)) {
                        if (unconditional && target == pc) {
                            ss << "if (g_Memory.GuestSelfLoopYield(ctx, " << HexStr(pc) << ")) return; goto loc_0x" << std::hex << target << ";";
                        } else {
                            ss << "goto loc_0x" << std::hex << target << ";";
                        }
                    } else if (discoveredFunctions.count(target)) {
                        ss << "{ " << GetFunctionName(target) << "(ctx); return; }";
                    } else {
                        ss << "{ g_Memory.DispatchIndirectBranch(ctx, " << HexStr(target) << "); return; }";
                    }
                }
                s = ss.str();
                break;
            }
            case 19: {
                uint32_t xo = (instr >> 1) & 0x3FF;
                if (xo == 16) { // bclr / blr / bclrl
                    bool lk = instr & 1;
                    uint32_t bo = (instr >> 21) & 0x1F;
                    uint32_t bi = (instr >> 16) & 0x1F;
                    if (lk) {
                        std::stringstream ss;
                        if ((bo & 0x14) != 0x14) {
                            ss << "if (EvaluateCondition(ctx, " << bo << ", " << bi << ")) ";
                        }
                        ss << "{ uint32_t target = ctx->lr; ctx->lr = " << HexStr(pc + 4) << "; g_Memory.DispatchIndirectBranch(ctx, target);" << (inRfiCaller ? " if (g_Memory.ShouldUnwindRfi(ctx)) return;" : "") << " }";
                        s = ss.str();
                    } else {
                        if ((bo & 0x14) == 0x14) {
                            s = "return;";
                        } else {
                            s = "if (EvaluateCondition(ctx, " + std::to_string(bo) + ", " + std::to_string(bi) + ")) return;";
                        }
                    }
                } else if (xo == 528) { // bcctr / bctr / bctrl
                    bool lk = instr & 1;
                    uint32_t bo = (instr >> 21) & 0x1F;
                    uint32_t bi = (instr >> 16) & 0x1F;
                    bool unconditional = ((bo & 0x14) == 0x14);

                    std::stringstream ss;
                    if (!unconditional) {
                        ss << "if (EvaluateCondition(ctx, " << bo << ", " << bi << ")) ";
                    }
                    // Target in una label interna a questa funzione (jump table bctr):
                    // vai diretto al blocco C++ invece di cadere nell'interprete fallback
                    // (per cube.dol era l'intero main loop: pochi fps e presentazione a scatti).
                    ss << "{ ";
                    if (lk) ss << "ctx->lr = " << HexStr(pc + 4) << "; ";
                    ss << "ctx->pc = ctx->ctr; switch (ctx->ctr) { ";
                    for (uint32_t lbl : internalLabels) {
                        std::stringstream ls;
                        ls << "loc_0x" << std::hex << lbl;
                        ss << "case " << HexStr(lbl) << ": goto " << ls.str() << "; ";
                    }
                    ss << "default: g_Memory.DispatchIndirectBranch(ctx, ctx->ctr); ";
                    if (!lk) ss << "return; ";
                    ss << "break; }";
                    if (lk && inRfiCaller) ss << " if (g_Memory.ShouldUnwindRfi(ctx)) return;";
                    ss << " }";
                    s = ss.str();
                } else if (xo == 33 || xo == 129 || xo == 193 || xo == 225 ||
                           xo == 257 || xo == 289 || xo == 417 || xo == 449) {
                    // crnor, crand, crxor, crnand, crandc, creqv, crorc, cror
                    uint32_t crD = (instr >> 21) & 0x1F;
                    uint32_t crA = (instr >> 16) & 0x1F;
                    uint32_t crB = (instr >> 11) & 0x1F;
                    s = "PPC_CROp(ctx, " + std::to_string(crD) + ", " + std::to_string(crA) + ", " + std::to_string(crB) + ", " + std::to_string(xo) + ");";
                } else if (xo == 0) { // mcrf
                    uint32_t crfD = (instr >> 23) & 7;
                    uint32_t crfS = (instr >> 18) & 7;
                    s = "PPC_Mcrf(ctx, " + std::to_string(crfD) + ", " + std::to_string(crfS) + ");";
                } else if (xo == 150) { // isync
                    ++diagnostics.isync;
                    s = "/* isync */;";
                } else if (xo == 50) { // rfi
                    // rfi carica pc=srr0: se non si sta uscendo verso lo Step loop (rfiUnwind),
                    // l'esecuzione continua al target (fallthrough se srr0 e' l'istruzione
                    // seguente, dispatch altrimenti). Senza, un crt0 che installa BAT e fa
                    // rfi verso _start (es. cube.dol) troncherebbe il bootstrap.
                    s = "PPC_HandleRfi(ctx); if (g_Memory.ShouldUnwindRfi(ctx)) return; if (ctx->pc != " + HexStr(pc + 4) + ") { g_Memory.DispatchIndirectBranch(ctx, ctx->pc); return; }";
                } else {
                    RecordUnsupported("Op19 XO " + std::to_string(xo));
                    s = "/* Op19 XO " + std::to_string(xo) + " */;";
                }
                break;
            }
            case 31: {
                uint32_t xo = (instr >> 1) & 0x3FF;
                switch (xo) {
                    case 0: { // cmp
                        uint32_t crfD = (instr >> 23) & 7;
                        s = "UpdateCRField(ctx, " + std::to_string(crfD) + ", (int32_t)" + RStr(rA) + ", (int32_t)" + RStr(rB) + ");";
                        break;
                    }
                    case 32: { // cmpl
                        uint32_t crfD = (instr >> 23) & 7;
                        s = "UpdateCRFieldLogical(ctx, " + std::to_string(crfD) + ", " + RStr(rA) + ", " + RStr(rB) + ");";
                        break;
                    }
                    case 266: // add
                    case 778: // addo
                        if (xo == 778) {
                            s = "{ uint32_t a = " + RStr(rA) + ", b = " + RStr(rB) + ", res = a + b; SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, (int32_t)b, (int32_t)res)); " + RStr(rD) + " = res; }";
                        } else {
                            s = RStr(rD) + " = " + RStr(rA) + " + " + RStr(rB) + ";";
                        }
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 10:  // addc
                    case 522: // addco
                        s = "{ uint32_t a = " + RStr(rA) + ", b = " + RStr(rB) + "; uint64_t res = (uint64_t)a + (uint64_t)b; SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 522 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, (int32_t)b, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 40:  // subf
                    case 552: // subfo
                        if (xo == 552) {
                            s = "{ uint32_t a = " + RStr(rA) + ", b = " + RStr(rB) + ", res = b - a; SetXEROverflow(ctx, CheckSubfOverflow((int32_t)a, (int32_t)b, (int32_t)res)); " + RStr(rD) + " = res; }";
                        } else {
                            s = RStr(rD) + " = " + RStr(rB) + " - " + RStr(rA) + ";";
                        }
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 8:   // subfc
                    case 520: // subfco
                        s = "{ uint32_t na = ~" + RStr(rA) + ", b = " + RStr(rB) + "; uint64_t res = (uint64_t)na + (uint64_t)b + 1ull; SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 520 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, (int32_t)b, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 104: // neg
                    case 616: // nego
                        if (xo == 616) {
                            s = "{ int32_t sv = (int32_t)" + RStr(rA) + "; SetXEROverflow(ctx, sv == INT32_MIN); " + RStr(rD) + " = (sv == INT32_MIN) ? (uint32_t)INT32_MIN : (uint32_t)(-sv); }";
                        } else {
                            s = RStr(rD) + " = (uint32_t)(-(int32_t)" + RStr(rA) + ");";
                        }
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 444: // or / mr
                        if (rD == rB) s = RStr(rA) + " = " + RStr(rD) + ";";
                        else s = RStr(rA) + " = " + RStr(rD) + " | " + RStr(rB) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 28: // and
                        s = RStr(rA) + " = " + RStr(rD) + " & " + RStr(rB) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 316: // xor
                        s = RStr(rA) + " = " + RStr(rD) + " ^ " + RStr(rB) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 124: // nor
                        s = RStr(rA) + " = ~(" + RStr(rD) + " | " + RStr(rB) + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 24: // slw
                        s = RStr(rA) + " = (" + RStr(rB) + " & 32) ? 0 : (" + RStr(rD) + " << (" + RStr(rB) + " & 31));";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 536: // srw
                        s = RStr(rA) + " = (" + RStr(rB) + " & 32) ? 0 : (" + RStr(rD) + " >> (" + RStr(rB) + " & 31));";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 824: { // srawi
                        uint32_t sh = (instr >> 11) & 0x1F;
                        s = RStr(rA) + " = PPC_sraw(ctx, " + RStr(rD) + ", " + std::to_string(sh) + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    }
                    case 55: { // lwzux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; " + RStr(rD) + " = g_Memory.Read32(ea); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 119: { // lbzux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; " + RStr(rD) + " = g_Memory.Read8(ea); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 247: { // stbux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; g_Memory.Write8(ea, (uint8_t)" + RStr(rD) + "); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 311: { // lhzux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; " + RStr(rD) + " = g_Memory.Read16(ea); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 343: { // lhax
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = RStr(rD) + " = (uint32_t)(int32_t)(int16_t)g_Memory.Read16(" + addr + ");";
                        break;
                    }
                    case 375: { // lhaux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; " + RStr(rD) + " = (uint32_t)(int32_t)(int16_t)g_Memory.Read16(ea); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 439: { // sthux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; g_Memory.Write16(ea, (uint16_t)" + RStr(rD) + "); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 476: // nand
                        s = RStr(rA) + " = ~(" + RStr(rD) + " & " + RStr(rB) + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 284: // eqv
                        s = RStr(rA) + " = ~(" + RStr(rD) + " ^ " + RStr(rB) + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 412: // orc
                        s = RStr(rA) + " = " + RStr(rD) + " | ~" + RStr(rB) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 20: { // lwarx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint32_t ea = " + addr + "; " + RStr(rD) + " = g_Memory.Read32(ea); ctx->reserveAddr = ea; ctx->reserved = true; }";
                        break;
                    }
                    case 150: { // stwcx.
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint32_t ea = " + addr + "; g_Memory.Write32(ea, " + RStr(rD) + "); ctx->reserved = false; ctx->SetCRField(0, 2 | ((ctx->xer >> 31) & 1)); }";
                        break;
                    }
                    case 23: // lwzx
                    case 310: { // eciwx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = RStr(rD) + " = g_Memory.Read32(" + addr + ");";
                        break;
                    }
                    case 151: // stwx
                    case 438: { // ecowx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "g_Memory.Write32(" + addr + ", " + RStr(rD) + ");";
                        break;
                    }
                    case 87: { // lbzx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = RStr(rD) + " = g_Memory.Read8(" + addr + ");";
                        break;
                    }
                    case 215: { // stbx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "g_Memory.Write8(" + addr + ", (uint8_t)" + RStr(rD) + ");";
                        break;
                    }
                    case 279: { // lhzx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = RStr(rD) + " = g_Memory.Read16(" + addr + ");";
                        break;
                    }
                    case 407: { // sthx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "g_Memory.Write16(" + addr + ", (uint16_t)" + RStr(rD) + ");";
                        break;
                    }
                    case 790: { // lhbrx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint16_t v = g_Memory.Read16(" + addr + "); " + RStr(rD) + " = WII_BYTESWAP16(v); }";
                        break;
                    }
                    case 534: { // lwbrx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint32_t v = g_Memory.Read32(" + addr + "); " + RStr(rD) + " = WII_BYTESWAP32(v); }";
                        break;
                    }
                    case 918: { // sthbrx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "g_Memory.Write16(" + addr + ", WII_BYTESWAP16((uint16_t)" + RStr(rD) + "));";
                        break;
                    }
                    case 662: { // stwbrx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "g_Memory.Write32(" + addr + ", WII_BYTESWAP32(" + RStr(rD) + "));";
                        break;
                    }
                    case 533: { // lswx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "PPC_Lsw(ctx, " + std::to_string(rD) + ", " + addr + ", ctx->xer & 0x7Fu);";
                        break;
                    }
                    case 597: { // lswi
                        uint32_t nb = rB ? rB : 32u;
                        std::string addr = (rA == 0) ? "0u" : RStr(rA);
                        s = "PPC_Lsw(ctx, " + std::to_string(rD) + ", " + addr + ", " + std::to_string(nb) + "u);";
                        break;
                    }
                    case 661: { // stswx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "PPC_Stsw(ctx, " + std::to_string(rD) + ", " + addr + ", ctx->xer & 0x7Fu);";
                        break;
                    }
                    case 725: { // stswi
                        uint32_t nb = rB ? rB : 32u;
                        std::string addr = (rA == 0) ? "0u" : RStr(rA);
                        s = "PPC_Stsw(ctx, " + std::to_string(rD) + ", " + addr + ", " + std::to_string(nb) + "u);";
                        break;
                    }
                    case 467: { // mtspr
                        uint32_t spr = (rB << 5) | rA;
                        s = "PPC_SetSPR(ctx, " + std::to_string(spr) + ", " + RStr(rD) + ");";
                        break;
                    }
                    case 371: // mftb / mftbu
                    case 339: { // mfspr
                        uint32_t spr = (rB << 5) | rA;
                        s = RStr(rD) + " = PPC_GetSPR(ctx, " + std::to_string(spr) + ");";
                        break;
                    }
                    case 83: // mfmsr
                        s = RStr(rD) + " = ctx->msr;";
                        break;
                    case 146: // mtmsr
                        s = "PPC_SetMSR(ctx, " + RStr(rD) + ");";
                        if (inRfiCaller) s += " if (g_Memory.ShouldUnwindRfi(ctx)) return;";
                        break;
                    case 210: // mtsr
                        s = "ctx->sr[" + std::to_string(rA & 15u) + "] = " + RStr(rD) + ";";
                        break;
                    case 242: // mtsrin
                        s = "ctx->sr[(" + RStr(rB) + " >> 28) & 15u] = " + RStr(rD) + ";";
                        break;
                    case 595: // mfsr
                        s = RStr(rD) + " = ctx->sr[" + std::to_string(rA & 15u) + "];";
                        break;
                    case 659: // mfsrin
                        s = RStr(rD) + " = ctx->sr[(" + RStr(rB) + " >> 28) & 15u];";
                        break;
                    case 19: // mfcr
                        s = RStr(rD) + " = ctx->cr;";
                        break;
                    case 512: // mcrxr
                        s = "PPC_Mcrxr(ctx, " + std::to_string((instr >> 23) & 7) + ");";
                        break;
                    case 11: // mulhwu
                        s = RStr(rD) + " = (uint32_t)(((uint64_t)" + RStr(rA) + " * (uint64_t)" + RStr(rB) + ") >> 32);";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 75: // mulhw
                        s = RStr(rD) + " = (uint32_t)(((int64_t)(int32_t)" + RStr(rA) + " * (int64_t)(int32_t)" + RStr(rB) + ") >> 32);";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 235: // mullw
                    case 747: // mullwo
                        if (xo == 747) {
                            s = "{ int64_t p = (int64_t)(int32_t)" + RStr(rA) + " * (int64_t)(int32_t)" + RStr(rB) + "; SetXEROverflow(ctx, p < INT32_MIN || p > INT32_MAX); " + RStr(rD) + " = (uint32_t)(int32_t)p; }";
                        } else {
                            s = RStr(rD) + " = (uint32_t)((int32_t)" + RStr(rA) + " * (int32_t)" + RStr(rB) + ");";
                        }
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 459: // divwu
                    case 971: // divwuo
                        s = RStr(rD) + " = PPC_divwu(ctx, " + RStr(rA) + ", " + RStr(rB) + ", " + (xo == 971 ? "true" : "false") + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 491: // divw
                    case 1003: // divwo
                        s = RStr(rD) + " = PPC_divw(ctx, " + RStr(rA) + ", " + RStr(rB) + ", " + (xo == 1003 ? "true" : "false") + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 26: // cntlzw
                        s = RStr(rA) + " = PPC_cntlzw(" + RStr(rD) + ");";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 60: // andc
                        s = RStr(rA) + " = " + RStr(rD) + " & ~" + RStr(rB) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 792: // sraw
                        s = RStr(rA) + " = PPC_sraw(ctx, " + RStr(rD) + ", " + RStr(rB) + " & 0x3Fu);";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 922: // extsh
                        s = RStr(rA) + " = (uint32_t)(int32_t)(int16_t)" + RStr(rD) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 954: // extsb
                        s = RStr(rA) + " = (uint32_t)(int32_t)(int8_t)" + RStr(rD) + ";";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rA) + ");";
                        break;
                    case 144: { // mtcrf
                        uint32_t crm = (instr >> 12) & 0xFF;
                        s = "{ uint32_t v = " + RStr(rD) + "; ";
                        for (int i = 0; i < 8; ++i) {
                            if (crm & (1 << (7 - i))) {
                                s += "ctx->SetCRField(" + std::to_string(i) + ", (v >> " + std::to_string(28 - i * 4) + ") & 0xF); ";
                            }
                        }
                        s += "}";
                        break;
                    }
                    case 183: { // stwux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; g_Memory.Write32(ea, " + RStr(rD) + "); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 138: // adde
                    case 650: // addeo
                        s = "{ uint32_t a = " + RStr(rA) + ", b = " + RStr(rB) + "; uint64_t res = (uint64_t)a + (uint64_t)b + (GetXERCarry(ctx) ? 1ull : 0ull); SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 650 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, (int32_t)b, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 136: // subfe
                    case 648: // subfeo
                        s = "{ uint32_t na = ~" + RStr(rA) + ", b = " + RStr(rB) + "; uint64_t res = (uint64_t)na + (uint64_t)b + (GetXERCarry(ctx) ? 1ull : 0ull); SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 648 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, (int32_t)b, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 202: // addze
                    case 714: // addzeo
                        s = "{ uint32_t a = " + RStr(rA) + "; uint64_t res = (uint64_t)a + (GetXERCarry(ctx) ? 1ull : 0ull); SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 714 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, 0, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 200: // subfze
                    case 712: // subfzeo
                        s = "{ uint32_t na = ~" + RStr(rA) + "; uint64_t res = (uint64_t)na + (GetXERCarry(ctx) ? 1ull : 0ull); SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 712 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, 0, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 232: // subfme
                    case 744: // subfmeo
                        s = "{ uint32_t na = ~" + RStr(rA) + "; uint64_t res = (uint64_t)na + 0xFFFFFFFFull + (GetXERCarry(ctx) ? 1ull : 0ull); SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 744 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, -1, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 234: // addme
                    case 746: // addmeo
                        s = "{ uint32_t a = " + RStr(rA) + "; uint64_t res = (uint64_t)a + 0xFFFFFFFFull + (GetXERCarry(ctx) ? 1ull : 0ull); SetXERCarry(ctx, (res >> 32) != 0); " + std::string(xo == 746 ? "SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, -1, (int32_t)(uint32_t)res)); " : "") + RStr(rD) + " = (uint32_t)res; }";
                        if (rc) s += " UpdateCR0(ctx, " + RStr(rD) + ");";
                        break;
                    case 535: { // lfsx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint32_t u = g_Memory.Read32(" + addr + "); float f; std::memcpy(&f, &u, 4); " + FStr(rD) + ".d = (double)f; " + FStr(rD) + ".ps[0] = f; " + FStr(rD) + ".ps[1] = f; }";
                        break;
                    }
                    case 567: { // lfsux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; uint32_t u = g_Memory.Read32(ea); float f; std::memcpy(&f, &u, 4); " + FStr(rD) + ".d = (double)f; " + FStr(rD) + ".ps[0] = f; " + FStr(rD) + ".ps[1] = f; " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 599: { // lfdx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint64_t u = ((uint64_t)g_Memory.Read32(" + addr + ") << 32) | g_Memory.Read32(" + addr + " + 4); " + FStr(rD) + ".u64 = u; " + FStr(rD) + ".ps[0] = (float)" + FStr(rD) + ".d; " + FStr(rD) + ".ps[1] = " + FStr(rD) + ".ps[0]; }";
                        break;
                    }
                    case 631: { // lfdux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; uint64_t u = ((uint64_t)g_Memory.Read32(ea) << 32) | g_Memory.Read32(ea + 4); " + FStr(rD) + ".u64 = u; " + FStr(rD) + ".ps[0] = (float)" + FStr(rD) + ".d; " + FStr(rD) + ".ps[1] = " + FStr(rD) + ".ps[0]; " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 663: { // stfsx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ float f = (float)" + FStr(rD) + ".d; uint32_t u; std::memcpy(&u, &f, 4); g_Memory.Write32(" + addr + ", u); }";
                        break;
                    }
                    case 695: { // stfsux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; float f = (float)" + FStr(rD) + ".d; uint32_t u; std::memcpy(&u, &f, 4); g_Memory.Write32(ea, u); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 727: { // stfdx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ g_Memory.Write32(" + addr + ", (uint32_t)(" + FStr(rD) + ".u64 >> 32)); g_Memory.Write32(" + addr + " + 4, (uint32_t)" + FStr(rD) + ".u64); }";
                        break;
                    }
                    case 759: { // stfdux
                        std::string addr = RStr(rA) + " + " + RStr(rB);
                        s = "{ uint32_t ea = " + addr + "; g_Memory.Write32(ea, (uint32_t)(" + FStr(rD) + ".u64 >> 32)); g_Memory.Write32(ea + 4, (uint32_t)" + FStr(rD) + ".u64); " + RStr(rA) + " = ea; }";
                        break;
                    }
                    case 983: { // stfiwx
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "{ uint32_t u = (uint32_t)" + FStr(rD) + ".u64; g_Memory.Write32(" + addr + ", u); }";
                        break;
                    }
                    case 4: { // tw
                        uint32_t to = (instr >> 21) & 0x1F;
                        s = "if (PPC_CheckTrap(" + std::to_string(to) + ", (int32_t)" + RStr(rA) + ", (int32_t)" + RStr(rB) + ")) return;";
                        break;
                    }
                    case 1014: { // dcbz
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "PPC_Dcbz(" + addr + ");";
                        break;
                    }
                    case 54: case 86: case 246: case 278: case 306: case 370:
                    case 470: case 566: case 598: case 758: case 854: case 978:
                    case 1010:
                        ++diagnostics.syncCacheTlbNoops;
                        s = "/* sync/cache/tlb nop */;";
                        break;
                    case 982: { // icbi
                        std::string addr = (rA == 0) ? RStr(rB) : (RStr(rA) + " + " + RStr(rB));
                        s = "g_Memory.jit.InvalidateRange(" + addr + ");";
                        break;
                    }
                    default:
                        RecordUnsupported("Op31 XO " + std::to_string(xo));
                        s = "/* Op31 XO: " + std::to_string(xo) + " */;";
                        break;
                }
                break;
            }
            case 59: { // single fp ops (operano su .d e aggiornano .d e .ps)
                uint32_t xo10 = (instr >> 1) & 0x3FF;
                uint32_t xo5 = (instr >> 1) & 0x1F;
                uint32_t fD = (instr >> 21) & 0x1F;
                uint32_t fA = (instr >> 16) & 0x1F;
                uint32_t fB = (instr >> 11) & 0x1F;
                uint32_t fC = (instr >> 6) & 0x1F;
                std::string syncPs = " " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d; " + FStr(fD) + ".ps[1] = " + FStr(fD) + ".ps[0];";
                if (rc) syncPs += " UpdateCR1(ctx);";
                if (xo5 == 25) { // fmuls
                    s = FStr(fD) + ".d = (double)(float)(" + FStr(fA) + ".d * " + FStr(fC) + ".d);" + syncPs;
                } else if (xo5 == 29) { // fmadds
                    s = FStr(fD) + ".d = (double)(float)(" + FStr(fA) + ".d * " + FStr(fC) + ".d + " + FStr(fB) + ".d);" + syncPs;
                } else if (xo5 == 28) { // fmsubs
                    s = FStr(fD) + ".d = (double)(float)(" + FStr(fA) + ".d * " + FStr(fC) + ".d - " + FStr(fB) + ".d);" + syncPs;
                } else if (xo5 == 31) { // fnmadds
                    s = FStr(fD) + ".d = (double)(float)(-(" + FStr(fA) + ".d * " + FStr(fC) + ".d + " + FStr(fB) + ".d));" + syncPs;
                } else if (xo5 == 30) { // fnmsubs
                    s = FStr(fD) + ".d = (double)(float)(-(" + FStr(fA) + ".d * " + FStr(fC) + ".d - " + FStr(fB) + ".d));" + syncPs;
                } else if (xo5 == 21 || xo10 == 21) { // fadds
                    s = FStr(fD) + ".d = (double)(float)(" + FStr(fA) + ".d + " + FStr(fB) + ".d);" + syncPs;
                } else if (xo5 == 20 || xo10 == 20) { // fsubs
                    s = FStr(fD) + ".d = (double)(float)(" + FStr(fA) + ".d - " + FStr(fB) + ".d);" + syncPs;
                } else if (xo5 == 18 || xo10 == 18) { // fdivs
                    s = FStr(fD) + ".d = (double)(float)(" + FStr(fA) + ".d / " + FStr(fB) + ".d);" + syncPs;
                } else if (xo5 == 22 || xo10 == 22) { // fsqrts
                    s = FStr(fD) + ".d = (double)(float)std::sqrt(" + FStr(fB) + ".d);" + syncPs;
                } else if (xo5 == 24 || xo10 == 24) { // fres
                    s = FStr(fD) + ".d = (double)(float)(1.0 / " + FStr(fB) + ".d);" + syncPs;
                } else {
                    RecordUnsupported("Op59 XO " + std::to_string(xo10) + " (xo5 " + std::to_string(xo5) + ")");
                    s = "/* Op59 XO: " + std::to_string(xo10) + " (xo5: " + std::to_string(xo5) + ") */;";
                }
                break;
            }
            case 63: { // floating point double ops / fmr
                uint32_t xo10 = (instr >> 1) & 0x3FF;
                uint32_t xo5 = (instr >> 1) & 0x1F;
                uint32_t fD = (instr >> 21) & 0x1F;
                uint32_t fA = (instr >> 16) & 0x1F;
                uint32_t fB = (instr >> 11) & 0x1F;
                uint32_t fC = (instr >> 6) & 0x1F;
                std::string tailRc = rc ? " UpdateCR1(ctx);" : "";
                // Controlla prima gli X-form esatti (xo10) per evitare collisioni con xo5 (A-form)
                if (xo10 == 0 || xo10 == 32) { // fcmpu / fcmpo
                    uint32_t crfD = (instr >> 23) & 7;
                    s = "PPC_CompareFP(ctx, " + std::to_string(crfD) + ", " + FStr(fA) + ".d, " + FStr(fB) + ".d);";
                } else if (xo10 == 64) { // mcrfs
                    uint32_t crfD = (instr >> 23) & 7;
                    uint32_t crfS = (instr >> 18) & 7;
                    s = "PPC_Mcrfs(ctx, " + std::to_string(crfD) + ", " + std::to_string(crfS) + ");";
                } else if (xo10 == 134) { // mtfsfi
                    uint32_t crfD = (instr >> 23) & 7;
                    uint32_t imm = (instr >> 12) & 0xF;
                    s = "PPC_Mtfsfi(ctx, " + std::to_string(crfD) + ", " + std::to_string(imm) + ");" + tailRc;
                } else if (xo10 == 72) { // fmr
                    s = FStr(fD) + " = " + FStr(fB) + ";" + tailRc;
                } else if (xo10 == 264) { // fabs
                    s = FStr(fD) + ".d = std::abs(" + FStr(fB) + ".d); " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo10 == 40) { // fneg
                    s = FStr(fD) + ".d = -" + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo10 == 136) { // fnabs
                    s = FStr(fD) + ".d = -std::abs(" + FStr(fB) + ".d); " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo10 == 12) { // frsp
                    s = FStr(fD) + ".d = (double)(float)" + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d; " + FStr(fD) + ".ps[1] = " + FStr(fD) + ".ps[0];" + tailRc;
                } else if (xo10 == 14 || xo10 == 15) { // fctiw / fctiwz
                    s = "PPC_Fctiw(ctx, " + std::to_string(fD) + ", " + FStr(fB) + ".d, " + (xo10 == 15 ? "true" : "false") + ");" + tailRc;
                } else if (xo10 == 583) { // mffs
                    s = FStr(fD) + ".u64 = ctx->fpscr;" + tailRc;
                } else if (xo10 == 711) { // mtfsf
                    uint32_t fm = (instr >> 17) & 0xFF;
                    s = "PPC_Mtfsf(ctx, " + std::to_string(fm) + ", (uint32_t)" + FStr(fB) + ".u64);" + tailRc;
                } else if (xo10 == 38) { // mtfsb1
                    uint32_t bt = (instr >> 21) & 0x1F;
                    s = "ctx->fpscr |= (1u << (31 - " + std::to_string(bt) + "));" + tailRc;
                } else if (xo10 == 70) { // mtfsb0
                    uint32_t bt = (instr >> 21) & 0x1F;
                    s = "ctx->fpscr &= ~(1u << (31 - " + std::to_string(bt) + "));" + tailRc;
                } else if (xo5 == 25) { // fmul
                    s = FStr(fD) + ".d = " + FStr(fA) + ".d * " + FStr(fC) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 29) { // fmadd
                    s = FStr(fD) + ".d = " + FStr(fA) + ".d * " + FStr(fC) + ".d + " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 28) { // fmsub
                    s = FStr(fD) + ".d = " + FStr(fA) + ".d * " + FStr(fC) + ".d - " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 31) { // fnmadd
                    s = FStr(fD) + ".d = -(" + FStr(fA) + ".d * " + FStr(fC) + ".d + " + FStr(fB) + ".d); " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 30) { // fnmsub
                    s = FStr(fD) + ".d = -(" + FStr(fA) + ".d * " + FStr(fC) + ".d - " + FStr(fB) + ".d); " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 21) { // fadd
                    s = FStr(fD) + ".d = " + FStr(fA) + ".d + " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 20) { // fsub
                    s = FStr(fD) + ".d = " + FStr(fA) + ".d - " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 18) { // fdiv
                    s = FStr(fD) + ".d = " + FStr(fA) + ".d / " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 22) { // fsqrt
                    s = FStr(fD) + ".d = std::sqrt(" + FStr(fB) + ".d); " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 23) { // fsel
                    s = FStr(fD) + ".d = (" + FStr(fA) + ".d >= 0.0) ? " + FStr(fC) + ".d : " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 24) { // fre
                    s = FStr(fD) + ".d = 1.0 / " + FStr(fB) + ".d; " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else if (xo5 == 26) { // frsqrte
                    s = FStr(fD) + ".d = 1.0 / std::sqrt(" + FStr(fB) + ".d); " + FStr(fD) + ".ps[0] = (float)" + FStr(fD) + ".d;" + tailRc;
                } else {
                    RecordUnsupported("Op63 XO " + std::to_string(xo10) + " (xo5 " + std::to_string(xo5) + ")");
                    s = "/* Op63 XO: " + std::to_string(xo10) + " (xo5: " + std::to_string(xo5) + ") */;";
                }
                break;
            }
            default:
                RecordUnsupported("Opcode " + std::to_string(op));
                s = "/* Opcode: " + std::to_string(op) + " */;";
                break;
        }

        return s;
    }
};

} // namespace WiiPort
