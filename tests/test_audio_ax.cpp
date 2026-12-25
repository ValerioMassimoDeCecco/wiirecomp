// Regression test del mixer AX Wii (ProcessAxCommandList), del DMA ARAM e del rate AI.
// Costruisce PB e command list sintetici in MEM1 e verifica gli output in memoria.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "wii_runtime.hpp"
#include "config_manager.hpp"

namespace WiiPort {
GameConfig g_Config;
NativeWiiRuntime g_Memory;
PPCContext g_GameContext;
}

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

namespace {

constexpr uint32_t PB_ADDR = 0x80010000u;
constexpr uint32_t SMP_ADDR = 0x80020000u;
constexpr uint32_t CMD_ADDR = 0x80030000u;
constexpr uint32_t SURR_ADDR = 0x80040000u;
constexpr uint32_t LR_ADDR = 0x80041000u;
constexpr uint32_t AUXW_ADDR = 0x80050000u;
constexpr uint32_t AUXR_ADDR = 0x80051000u;

uint8_t* M1(uint32_t va) { return g_Memory.mem1 + (va - 0x80000000u); }

void W16(uint32_t va, uint16_t v) { uint8_t* p = M1(va); p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
void W32(uint32_t va, uint32_t v) {
    uint8_t* p = M1(va);
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
uint16_t R16(uint32_t va) { uint8_t* p = M1(va); return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
uint32_t R32(uint32_t va) {
    uint8_t* p = M1(va);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
int16_t RS16(uint32_t va) { return (int16_t)R16(va); }
int32_t RS32(uint32_t va) { return (int32_t)R32(va); }

void ClearRegion() {
    std::memset(g_Memory.mem1 + 0x10000, 0, 0x60000);
    std::memset(g_Memory.mem2 + 0x10000, 0, 0x1000);
}

// Voce con volume pieno su tutti i bus usati dal test, ratio 1.0, no loop.
void InitVoice(uint32_t pb, uint16_t fmt, uint32_t dspStart, uint32_t dspEnd, uint32_t mc) {
    W32(pb + 12, mc);
    W16(pb + 16, 1);          // running
    W16(pb + 20, 0x8000);     // mainL vol
    W16(pb + 24, 0x8000);     // mainR vol
    W16(pb + 28, 0x8000);     // auxA L vol
    W16(pb + 52, 0x8000);     // mainS vol
    W16(pb + 106, 0x8000);    // vol_env
    W16(pb + 112, fmt);
    W32(pb + 114, dspStart);
    W32(pb + 118, dspEnd);
    W32(pb + 122, dspStart);
    W32(pb + 166, 0x00010000u); // ratio 1.0
}

// Campioni LR in formato AI (R,L big-endian) all'indirizzo lr.
void BuildCmdList(uint32_t cmd, uint32_t pb, uint32_t surround, uint32_t lr) {
    W16(cmd + 0, 0x0004); W32(cmd + 2, pb);
    W16(cmd + 6, 0x000B); W16(cmd + 8, 0x8000); W32(cmd + 10, surround); W32(cmd + 14, lr);
    W16(cmd + 18, 0x000E);
}

void FillPcm16(uint32_t va, int16_t v, int n) {
    for (int i = 0; i < n; ++i) W16(va + (uint32_t)i * 2u, (uint16_t)v);
}

// Coppia LR del campione j: R a lr+j*4, L a lr+j*4+2
int16_t OutL(int j) { return RS16(LR_ADDR + (uint32_t)j * 4u + 2u); }
int16_t OutR(int j) { return RS16(LR_ADDR + (uint32_t)j * 4u); }

void TestPcm16() {
    ClearRegion();
    FillPcm16(SMP_ADDR, 0x4000, 96);
    InitVoice(PB_ADDR, 10, 0x00010000u, 0x00010000u + 95u, 0x3u); // main L|R
    BuildCmdList(CMD_ADDR, PB_ADDR, SURR_ADDR, LR_ADDR);
    g_Memory.ProcessAxCommandList(CMD_ADDR);
    CHECK(OutL(0) == 0);              // ritardo di interpolazione: primo campione = prev (0)
    CHECK(OutL(1) == 0x4000);
    CHECK(OutR(1) == 0x4000);
    CHECK(OutL(95) == 0x4000);
    CHECK(R32(PB_ADDR + 122) == 0x00010000u + 96u); // cur_addr aggiornato nel PB
    CHECK(R16(PB_ADDR + 16) == 1);                  // voce ancora in esecuzione
    std::printf("ok: PCM16\n");
}

void TestPcm8() {
    ClearRegion();
    for (int i = 0; i < 96; ++i) M1(SMP_ADDR + 0x2000)[i] = 0x40; // phys 0x22000
    InitVoice(PB_ADDR, 25, 0x00022000u, 0x00022000u + 95u, 0x3u);
    BuildCmdList(CMD_ADDR, PB_ADDR, SURR_ADDR, LR_ADDR);
    g_Memory.ProcessAxCommandList(CMD_ADDR);
    CHECK(OutL(1) == 0x4000); // (int8)0x40 << 8
    CHECK(OutL(50) == 0x4000);
    std::printf("ok: PCM8\n");
}

void TestAdpcm() {
    ClearRegion();
    uint8_t* frame = M1(SMP_ADDR + 0x1000); // phys 0x21000
    frame[0] = 0x00;                        // pred_scale: scale=1, pred=0 (coef 0,0)
    for (int i = 1; i <= 7; ++i) frame[i] = 0x77; // nibble +7
    // indirizzo DSP ADPCM: byte = addr >> 1  ->  addr = phys * 2
    InitVoice(PB_ADDR, 0, 0x00042000u, 0x00042000u + 16u, 0x3u);
    BuildCmdList(CMD_ADDR, PB_ADDR, SURR_ADDR, LR_ADDR);
    g_Memory.ProcessAxCommandList(CMD_ADDR);
    CHECK(OutL(1) == 7);
    CHECK(OutL(20) == 0);                    // voce ferma: campioni azzerati
    CHECK((int16_t)R16(PB_ADDR + 162) == 7); // yn1 scritto nel PB
    CHECK(M1(PB_ADDR + 161)[0] == 0);        // pred_scale (byte basso) scritto nel PB
    std::printf("ok: ADPCM\n");
}

void TestLpf() {
    ClearRegion();
    FillPcm16(SMP_ADDR, 0x4000, 96);
    InitVoice(PB_ADDR, 10, 0x00010000u, 0x00010000u + 95u, 0x3u);
    W16(PB_ADDR + 186, 1);       // lpf on
    W16(PB_ADDR + 190, 0x4000);  // a0
    W16(PB_ADDR + 192, 0x4000);  // b0
    BuildCmdList(CMD_ADDR, PB_ADDR, SURR_ADDR, LR_ADDR);
    g_Memory.ProcessAxCommandList(CMD_ADDR);
    CHECK(OutL(1) == 8192);   // (0x4000*16384)>>15
    CHECK(OutL(2) == 12288);  // convergenza verso 16384
    std::printf("ok: LPF\n");
}

void TestBiquad() {
    ClearRegion();
    FillPcm16(SMP_ADDR, 0x4000, 96);
    InitVoice(PB_ADDR, 10, 0x00010000u, 0x00010000u + 95u, 0x3u);
    W16(PB_ADDR + 194, 1);       // biquad on
    W16(PB_ADDR + 204, 0x4000);  // b0 (identita' con gli altri coefficienti a 0)
    BuildCmdList(CMD_ADDR, PB_ADDR, SURR_ADDR, LR_ADDR);
    g_Memory.ProcessAxCommandList(CMD_ADDR);
    CHECK(OutL(1) == 0x4000);
    CHECK(OutL(95) == 0x4000);
    CHECK((int16_t)R16(PB_ADDR + 196) == 0x4000); // xn1 = ultimo ingresso
    CHECK((int16_t)R16(PB_ADDR + 200) == 0x4000); // yn1 = ultima uscita
    std::printf("ok: biquad\n");
}

void TestSurroundAux() {
    ClearRegion();
    FillPcm16(SMP_ADDR, 0x4000, 96);
    InitVoice(PB_ADDR, 10, 0x00010000u, 0x00010000u + 95u, 0x3u | 0x8u | 0x10000u); // +surround, +auxA L
    uint32_t cmd = CMD_ADDR;
    W16(cmd + 0, 0x0004); W32(cmd + 2, PB_ADDR);
    W16(cmd + 6, 0x0005); W16(cmd + 8, 0x8000); W32(cmd + 10, AUXW_ADDR); W32(cmd + 14, AUXR_ADDR);
    W16(cmd + 18, 0x000B); W16(cmd + 20, 0x8000); W32(cmd + 22, SURR_ADDR); W32(cmd + 26, LR_ADDR);
    W16(cmd + 30, 0x000E);
    g_Memory.ProcessAxCommandList(CMD_ADDR);
    CHECK(RS32(AUXW_ADDR + 4) == 0x4000);      // piano L auxA, campione 1 (s32 BE)
    CHECK(RS32(SURR_ADDR + 4) == 0x4000);      // piano surround del buffer di output
    CHECK(OutL(1) == 0x4000);
    std::printf("ok: surround+aux\n");
}

void TestAramDma() {
    ClearRegion();
    g_Memory.disc.isOpen = false;
    g_Memory.Reset();
    CHECK((g_Memory.dspCsr & 0x20u) == 0u);
    for (int i = 0; i < 32; ++i) g_Memory.mem1[0x60000 + i] = (uint8_t)(0xA0 + i);
    auto& rt = g_Memory;
    rt.HandleMMIO_Write(0xCC005020, 0x0006, 2u); // MMAddr hi = 6
    rt.HandleMMIO_Write(0xCC005022, 0x0000, 2u); // MMAddr lo = 0 -> phys 0x60000
    rt.HandleMMIO_Write(0xCC005024, 0x0001, 2u); // ARAddr hi = 1 -> 0x10000
    rt.HandleMMIO_Write(0xCC005026, 0x0000, 2u);
    rt.HandleMMIO_Write(0xCC005028, 0x0000, 2u); // dir = MRAM -> ARAM, count hi = 0
    rt.HandleMMIO_Write(0xCC00502A, 32, 2u);     // count lo + trigger
    CHECK(rt.arDmaMm == 0x60000u);
    CHECK(rt.arDmaAr == 0x10000u);
    CHECK(std::memcmp(rt.mem2 + 0x10000, rt.mem1 + 0x60000, 32) == 0);
    CHECK((rt.dspCsr & 0x20u) != 0u); // ARINT

    std::memset(rt.mem1 + 0x60000, 0, 32);
    rt.HandleMMIO_Write(0xCC005028, 0x8000, 2u); // dir = ARAM -> MRAM
    rt.HandleMMIO_Write(0xCC00502A, 32, 2u);
    CHECK(rt.arDmaDir);
    CHECK(rt.mem1[0x60000] == 0xA0 && rt.mem1[0x60000 + 31] == 0xBF);
    std::printf("ok: ARAM DMA\n");
}

void TestAiRate() {
    g_Memory.aiCtrl = 0x40u; // AIDFR=1
    CHECK(g_Memory.AiSampleRate() == 32000u);
    g_Memory.aiCtrl = 0u;    // AIDFR=0
    CHECK(g_Memory.AiSampleRate() == 48000u);
    std::printf("ok: AI rate\n");
}

} // namespace

int main() {
    g_Memory.disc.isOpen = true;
    TestPcm16();
    TestPcm8();
    TestAdpcm();
    TestLpf();
    TestBiquad();
    TestSurroundAux();
    TestAramDma();
    TestAiRate();
    std::printf("ALL AUDIO TESTS PASSED\n");
    return 0;
}
