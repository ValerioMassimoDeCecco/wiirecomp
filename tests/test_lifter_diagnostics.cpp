// Unit test for PPCLifter diagnostics: unsupported instructions and no-op
// classes must be counted explicitly instead of vanishing into comments.
#include "ppc_lifter.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace WiiPort;

static bool MakeDol(DolExecutable& dol, const std::vector<uint32_t>& words, uint32_t base = 0x80004000) {
    dol = DolExecutable{};
    dol.entryPoint = base;
    DolSection sec{};
    sec.offset = 0x100;
    sec.address = base;
    sec.size = (uint32_t)(words.size() * 4);
    sec.isText = true;
    sec.data.resize(sec.size);
    for (size_t i = 0; i < words.size(); ++i) {
        sec.data[i * 4 + 0] = (uint8_t)(words[i] >> 24);
        sec.data[i * 4 + 1] = (uint8_t)(words[i] >> 16);
        sec.data[i * 4 + 2] = (uint8_t)(words[i] >> 8);
        sec.data[i * 4 + 3] = (uint8_t)(words[i]);
    }
    dol.sections.push_back(sec);
    return true;
}

static int failures = 0;

static void Check(bool cond, const char* what) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

int main() {
    {
        const std::vector<uint32_t> words = {
            0x00000000, // op0: nop / padding
            0x60000000, // op24: ori nop
            0x4C00012C, // op19 xo150: isync
            0x7C0004AC, // op31 xo598: sync/cache/tlb nop
            0x10000004, // op4 xo10=2 (xo5=2): non supportata
            0x4C0007CE, // op19 xo999: non supportata
            0x7C000006, // op31 xo3: non supportata
            0x04000000, // opcode 1: non supportato
            0x4E800020, // blr
        };
        DolExecutable dol;
        MakeDol(dol, words);
        PPCLifter lifter(dol);
        std::string body = lifter.LiftFunction(dol.entryPoint);
        const LifterDiagnostics& d = lifter.diagnostics;

        Check(d.instructions == words.size(), "instructions counter");
        Check(d.nopPadding == 1, "nop/padding counter");
        Check(d.nopOri == 1, "nop/ori counter");
        Check(d.isync == 1, "isync counter");
        Check(d.syncCacheTlbNoops == 1, "sync/cache/tlb nop counter");
        Check(d.unsupportedTotal == 4, "unsupported total");
        Check(d.unsupported.size() == 4, "unsupported labels unique");
        Check(d.unsupported.count("Op4 XO 2 (xo5 2)") == 1, "Op4 unsupported label");
        Check(d.unsupported.count("Op19 XO 999") == 1, "Op19 unsupported label");
        Check(d.unsupported.count("Op31 XO 3") == 1, "Op31 unsupported label");
        Check(d.unsupported.count("Opcode 1") == 1, "unknown opcode label");
        Check(body.find("/* nop / padding */;") != std::string::npos, "nop/padding comment emitted");
        Check(body.find("/* isync */;") != std::string::npos, "isync comment emitted");
        Check(body.find("/* sync/cache/tlb nop */;") != std::string::npos, "sync/cache/tlb comment emitted");
        Check(body.find("/* Op4 XO: 2 (xo5: 2) */;") != std::string::npos, "Op4 comment emitted");
        Check(body.find("/* Op19 XO 999 */;") != std::string::npos, "Op19 comment emitted");
        Check(body.find("/* Op31 XO: 3 */;") != std::string::npos, "Op31 comment emitted");
        Check(body.find("/* Opcode: 1 */;") != std::string::npos, "Opcode comment emitted");
    }
    {
        // Una funzione pulita non deve riportare falsi positivi.
        const std::vector<uint32_t> words = {
            0x3860002A, // li r3, 42
            0x4E800020, // blr
        };
        DolExecutable dol;
        MakeDol(dol, words);
        PPCLifter lifter(dol);
        lifter.LiftFunction(dol.entryPoint);
        const LifterDiagnostics& d = lifter.diagnostics;
        Check(d.instructions == 2, "clean instructions counter");
        Check(d.unsupportedTotal == 0, "clean unsupported total");
        Check(d.unsupported.empty(), "clean unsupported map");
        Check(d.nopPadding == 0 && d.nopOri == 0 && d.isync == 0 && d.syncCacheTlbNoops == 0,
              "clean no-op counters");
    }
    if (failures != 0) {
        std::fprintf(stderr, "%d lifter diagnostics check(s) failed\n", failures);
        return 1;
    }
    std::printf("ALL LIFTER DIAGNOSTICS TESTS PASSED\n");
    return 0;
}
