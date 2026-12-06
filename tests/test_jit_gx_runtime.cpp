#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>
#include "ppc_bitops.hpp"
#include "wii_types.hpp"
#include "mod_engine.hpp"
#define private public
#include "gx_fifo.hpp"
#undef private
#include "ppc_jit_x64.hpp"

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

static void WriteBE32(uint8_t* mem1, uint32_t pc, uint32_t ins) {
    uint32_t off = pc - 0x80000000u;
    mem1[off + 0] = (uint8_t)(ins >> 24);
    mem1[off + 1] = (uint8_t)(ins >> 16);
    mem1[off + 2] = (uint8_t)(ins >> 8);
    mem1[off + 3] = (uint8_t)ins;
}

static uint32_t EncOp63(uint32_t rD, uint32_t rA, uint32_t rB, uint32_t xo10) {
    return (63u << 26) | (rD << 21) | (rA << 16) | (rB << 11) | (xo10 << 1);
}
static uint32_t EncOp31(uint32_t rD, uint32_t rA, uint32_t rB, uint32_t xo10, bool rc = false) {
    return (31u << 26) | (rD << 21) | (rA << 16) | (rB << 11) | (xo10 << 1) | (rc ? 1u : 0u);
}

static uint64_t ExpectedFctiwz(double v) {
    double rv = std::trunc(v);
    int32_t iv = (rv >= 2147483647.0) ? INT32_MAX : (rv <= -2147483648.0 || std::isnan(v)) ? INT32_MIN : (int32_t)rv;
    return 0xFFF8000000000000ULL | (uint32_t)iv;
}

static uint32_t EncB(uint32_t curPc, uint32_t target, bool lk = false) {
    int32_t rel = (int32_t)(target - curPc);
    return (18u << 26) | ((uint32_t)rel & 0x03FFFFFCu) | (lk ? 1u : 0u);
}
static uint32_t EncBctr(bool lk = false) {
    return (19u << 26) | (20u << 21) | (528u << 1) | (lk ? 1u : 0u);
}
static uint32_t EncAddi(uint32_t rD, uint32_t rA, int16_t imm) {
    return (14u << 26) | (rD << 21) | (rA << 16) | ((uint32_t)(uint16_t)imm);
}
static uint32_t EncStw(uint32_t rS, int16_t d, uint32_t rA) {
    return (36u << 26) | (rS << 21) | (rA << 16) | ((uint32_t)(uint16_t)d);
}
static uint32_t EncLwz(uint32_t rD, int16_t d, uint32_t rA) {
    return (32u << 26) | (rD << 21) | (rA << 16) | ((uint32_t)(uint16_t)d);
}
static uint32_t EncodeFogFloat20(float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    return (((u >> 31) & 1u) << 19) | (((u >> 23) & 0xFFu) << 11) | ((u >> 12) & 0x7FFu);
}

int main() {
    // 1. Test JIT opcodes: fctiwz, cntlzw, mulhw, mulhwu, divw, divwu
    std::vector<uint8_t> mem1(0x10000, 0), mem2(0x10000, 0);
    std::vector<void (*)(PPCContext*)> disp(0x4000, nullptr);
    PPCJitX64 jit;
    PPCContext ctx;
    const uint32_t kBase = 0x80001000u;
    WriteBE32(mem1.data(), kBase + 0,  EncOp63(2, 0, 1, 15));          // fctiwz f2, f1
    WriteBE32(mem1.data(), kBase + 4,  EncOp31(3, 4, 0, 26, true));    // cntlzw. r4, r3
    WriteBE32(mem1.data(), kBase + 8,  EncOp31(5, 6, 7, 75));          // mulhw r5, r6, r7
    WriteBE32(mem1.data(), kBase + 12, EncOp31(8, 6, 7, 11));          // mulhwu r8, r6, r7
    WriteBE32(mem1.data(), kBase + 16, EncOp31(9, 10, 11, 491));       // divw r9, r10, r11
    WriteBE32(mem1.data(), kBase + 20, EncOp31(12, 10, 11, 459));      // divwu r12, r10, r11
    WriteBE32(mem1.data(), kBase + 24, 0x4E800020u);                   // blr

    const double fvals[] = { 0.0, 1.9, -1.9, 2147483647.0, 1e12, -1e12, std::numeric_limits<double>::infinity(),
                             -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN() };
    for (double fv : fvals) {
        ctx.Reset();
        ctx.pc = kBase;
        ctx.f[1].d = fv;
        ctx.r[3] = 0x00018000u;
        ctx.r[6] = 0x80000002u;
        ctx.r[7] = 4u;
        ctx.r[10] = 0x80000000u;
        ctx.r[11] = 0xFFFFFFFFu;
        uint64_t steps = 0; uint8_t ex = 0;
        bool ok = jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex);
        CHECK(ok && steps == 7);
        CHECK(ctx.f[2].u64 == ExpectedFctiwz(fv));
        CHECK(ctx.r[4] == 15u);
        CHECK((ctx.cr >> 28) == 4u); // CR0 > 0
        CHECK(ctx.r[5] == 0xFFFFFFFEu); // signed high half of -2147483646 * 4
        CHECK(ctx.r[8] == 2u);          // unsigned high half
        CHECK(ctx.r[9] == 0u);          // INT32_MIN / -1 -> 0
        CHECK(ctx.r[12] == 0u);         // 0x80000000 / 0xFFFFFFFF -> 0
    }
    ctx.Reset();
    ctx.pc = kBase;
    ctx.f[1].d = 42.75;
    ctx.r[3] = 0u;
    ctx.r[10] = 100u;
    ctx.r[11] = 0u;
    uint64_t steps = 0; uint8_t ex = 0;
    CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex));
    CHECK(ctx.f[2].u64 == ExpectedFctiwz(42.75));
    CHECK(ctx.r[4] == 32u);
    CHECK(ctx.r[9] == 0u && ctx.r[12] == 0u);

    // 2. Test FastFloor64 / FastCeil64 and GX PE + TEV fast paths
    CHECK(GXCommandProcessor::FastFloor64(-1.5) == -2 && GXCommandProcessor::FastCeil64(-1.5) == -1);
    CHECK(GXCommandProcessor::FastFloor64(1.0) == 1 && GXCommandProcessor::FastCeil64(1.0) == 1);
    CHECK(GXCommandProcessor::FastFloor64(-0.3) == -1 && GXCommandProcessor::FastCeil64(-0.3) == 0);

    auto gx = std::make_unique<GXCommandProcessor>();
    std::vector<uint8_t> gm1(0x10000, 0), gm2(0x10000, 0);
    gx->BindMemory(gm1.data(), gm1.size(), gm2.data(), gm2.size(), nullptr);
    gm1[0x2000 + 0] = 128; gm1[0x2000 + 1] = 100;
    gm1[0x2000 + 32] = 150; gm1[0x2000 + 33] = 200;
    GXCommandProcessor::QueuedState st;
    gx->HandleBPRegister(0x40, (1u << 0) | (7u << 1) | (1u << 4)); // ZMode: enable=1, ALWAYS(7), zUpdate=1
    gx->HandleBPRegister(0x41, (1u << 0) | (1u << 3) | (1u << 4) | (5u << 5) | (4u << 8)); // Blend 4/5
    gx->HandleBPRegister(0xF3, 16u | (4u << 16) | (0u << 19) | (1u << 22)); // Alpha > 16 OR NEVER
    gx->HandleBPRegister(0x00, 0u | (1u << 4) | (1u << 10)); // 2 stages
    gx->HandleBPRegister(0x28, 0u | (1u << 6) | (0u << 7)); // stage0: tex0, tc0, ras0
    gx->HandleBPRegister(0x88, 0u | (0u << 10) | (6u << 20)); // tex0: 1x1 RGBA8
    gx->HandleBPRegister(0x94, 0x80002000u >> 5);
    gx->HandleBPRegister(0xC0, (15u << 12) | (8u << 8) | (2u << 4) | 15u | (1u << 19));
    gx->HandleBPRegister(0xC1, (7u << 13) | (4u << 10) | (1u << 7) | (7u << 4) | (1u << 19));
    gx->HandleBPRegister(0xC2, (15u << 12) | (0u << 8) | (4u << 4) | 6u | (1u << 19));
    gx->HandleBPRegister(0xC3, (7u << 13) | (0u << 10) | (2u << 7) | (7u << 4) | (1u << 19));
    gx->HandleBPRegister(0xE0, 0xFFu << 12);
    gx->HandleBPRegister(0xE2, 200u | (128u << 12));
    gx->HandleBPRegister(0xE3, 255u | (255u << 12));
    gx->HandleBPRegister(0xE4, 128u);
    gx->HandleBPRegister(0xE5, 255u | (255u << 12));
    gx->HandleBPRegister(0xE6, 10u);
    gx->HandleBPRegister(0xE7, 20u | (30u << 12));
    gx->BuildQueuedState(st);
    CHECK(st.peFastKind == ((1u << 2) | 2u | 1u));
    CHECK(st.alphaSimpleGt && st.alphaGtThresh == 16);
    CHECK(st.tevFastMode == GXCommandProcessor::TEV_TEX_MUL_ADD_CONST);
    uint8_t fastOut[4]{}, genOut[4]{};
    const int32_t ras[4] = {255, 255, 255, 255};
    GXCommandProcessor::EvaluateTEVImpl(st, ras, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, fastOut);
    GXCommandProcessor::EvaluateTEVGeneric(st, ras, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, genOut);
    CHECK(std::memcmp(fastOut, genOut, 4) == 0);

    // 3a. Verify AlphaTest rejection leaves Z and color untouched when px[3]==0 <= 16
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0xFF0A141Eu);
    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
    RasterVertex rv0{}, rv1{}, rv2{}, rv3{};
    rv0.sx = 0.0f; rv0.sy = 0.0f; rv0.sz = 1000.0f; rv0.invW = 1.0f; rv0.u[0] = 0.0f; rv0.v[0] = 0.0f;
    rv1.sx = 10.0f; rv1.sy = 0.0f; rv1.sz = 1000.0f; rv1.invW = 1.0f; rv1.u[0] = 1.0f; rv1.v[0] = 0.0f;
    rv2.sx = 10.0f; rv2.sy = 10.0f; rv2.sz = 1000.0f; rv2.invW = 1.0f; rv2.u[0] = 1.0f; rv2.v[0] = 1.0f;
    rv3.sx = 0.0f; rv3.sy = 10.0f; rv3.sz = 1000.0f; rv3.invW = 1.0f; rv3.u[0] = 0.0f; rv3.v[0] = 1.0f;
    gx->stateDirty = true;
    gx->QueueTriangle(rv0, rv1, rv2);
    gx->QueueTriangle(rv0, rv2, rv3);
    gx->FlushRasterBatch();
    CHECK(gx->efbDepth24[5 * GXCommandProcessor::EFB_MAX_W + 5] == 0x00FFFFFFu);
    CHECK(gx->efbColor[5 * GXCommandProcessor::EFB_MAX_W + 5] == 0xFF0A141Eu);

    // 3b. Set reg2.a = 200 -> alpha > 16 -> writes depth 1000 and blends color
    gx->HandleBPRegister(0xE4, 128u | (200u << 12));
    gx->stateDirty = true;
    gx->QueueTriangle(rv0, rv1, rv2);
    gx->QueueTriangle(rv0, rv2, rv3);
    gx->FlushRasterBatch();
    CHECK(gx->efbDepth24[5 * GXCommandProcessor::EFB_MAX_W + 5] == 1000u);
    CHECK(gx->efbColor[5 * GXCommandProcessor::EFB_MAX_W + 5] != 0xFF0A141Eu);
    CHECK(gx->efbDepth24[2 * GXCommandProcessor::EFB_MAX_W + 8] == 1000u);
    CHECK(gx->efbColor[2 * GXCommandProcessor::EFB_MAX_W + 8] != 0xFF0A141Eu);

    // 4. Test 4-stage TEV_LERP2_MUL_ADD parity + PE_ALPHA_ZALW
    gx->HandleBPRegister(0x41, (0u << 0) | (0u << 3) | (1u << 4) | (5u << 5) | (4u << 8));
    gx->HandleBPRegister(0xF3, 7u << 16 | 7u << 19);
    gx->HandleBPRegister(0x00, 0u | (1u << 4) | (3u << 10));
    gx->HandleBPRegister(0x28, 0u | (1u << 6) | (0u << 7) | (0u << 12) | (1u << 18) | (0u << 19));
    gx->HandleBPRegister(0x29, (0u << 6) | (0u << 7) | (0u << 18) | (0u << 19));
    gx->HandleBPRegister(0xC0, (8u << 12) | (9u << 8) | (14u << 4) | 15u | (1u << 19));
    gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (7u << 4) | (1u << 19));
    gx->HandleBPRegister(0xC2, (0u << 12) | (8u << 8) | (14u << 4) | 15u | (1u << 19));
    gx->HandleBPRegister(0xC3, (4u << 13) | (7u << 10) | (7u << 7) | (7u << 4) | (1u << 19));
    gx->HandleBPRegister(0xC4, (15u << 12) | (0u << 8) | (2u << 4) | 15u | (1u << 19));
    gx->HandleBPRegister(0xC5, (7u << 13) | (0u << 10) | (1u << 7) | (7u << 4) | (1u << 19));
    gx->HandleBPRegister(0xC6, (15u << 12) | (0u << 8) | (4u << 4) | 6u | (1u << 19));
    gx->HandleBPRegister(0xC7, (7u << 13) | (0u << 10) | (2u << 7) | (7u << 4) | (1u << 19));
    gx->HandleBPRegister(0xF6, 0x4u | (13u << 4) | (12u << 14));
    gx->HandleBPRegister(0xE0, (1u << 23) | 80u | (255u << 12));
    gx->HandleBPRegister(0xE1, (1u << 23) | 160u | (120u << 12));
    gx->HandleBPRegister(0xE2, (1u << 23) | 200u | (255u << 12));
    gx->HandleBPRegister(0xE3, (1u << 23) | 100u | (150u << 12));
    gx->BuildQueuedState(st);
    CHECK(st.peFastKind == GXCommandProcessor::PE_ALPHA_ZALW);
    CHECK(st.tevFastMode == GXCommandProcessor::TEV_LERP2_MUL_ADD);
    uint8_t l2Fast[4]{}, l2Gen[4]{};
    GXCommandProcessor::EvaluateTEVImpl(st, ras, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, l2Fast);
    GXCommandProcessor::EvaluateTEVGeneric(st, ras, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, l2Gen);
    CHECK(std::memcmp(l2Fast, l2Gen, 4) == 0);
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0x11223344u);
    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
    gx->stateDirty = true;
    rv0.sz = rv1.sz = rv2.sz = rv3.sz = 500.0f;
    gx->QueueTriangle(rv0, rv1, rv2);
    gx->QueueTriangle(rv0, rv2, rv3);
    gx->FlushRasterBatch();
    CHECK(gx->efbDepth24[5 * GXCommandProcessor::EFB_MAX_W + 5] == 500u);
    CHECK((gx->efbColor[5 * GXCommandProcessor::EFB_MAX_W + 5] & 0x00FFFFFFu) == 0x00223344u);
    CHECK((gx->efbColor[5 * GXCommandProcessor::EFB_MAX_W + 5] >> 24) == l2Gen[3]);

    // 5. Test direct x64 JIT block-to-block cache chaining + InvalidateRange + loop bound + EXIT_BAIL
    const uint32_t b1 = 0x80002000u, b2 = 0x80002010u, c1 = 0x80002100u, t1 = 0x80002200u, e1 = 0x80002300u, kStop = 0x80009000u;
    WriteBE32(mem1.data(), b1 + 0,  0x7C0802A6u);
    WriteBE32(mem1.data(), b1 + 4,  EncStw(0, 0, 1));
    WriteBE32(mem1.data(), b1 + 8,  EncAddi(3, 3, 10));
    WriteBE32(mem1.data(), b1 + 12, EncB(b1 + 12, c1, true));
    WriteBE32(mem1.data(), b2 + 0,  EncLwz(0, 0, 1));
    WriteBE32(mem1.data(), b2 + 4,  0x7C0803A6u);
    WriteBE32(mem1.data(), b2 + 8,  EncAddi(3, 3, 5));
    WriteBE32(mem1.data(), b2 + 12, EncB(b2 + 12, t1, false));
    WriteBE32(mem1.data(), c1 + 0,  EncAddi(3, 3, 2));
    WriteBE32(mem1.data(), c1 + 4,  0x4E800020u);
    WriteBE32(mem1.data(), t1 + 0,  EncBctr(false));
    WriteBE32(mem1.data(), e1 + 0,  EncAddi(3, 3, 3));
    WriteBE32(mem1.data(), e1 + 4,  0x4E800020u);
    const uint32_t warmStack = 0x80008000u;
    int32_t depth = 0;
    ctx.Reset(); ctx.r[1] = warmStack; ctx.pc = c1; ctx.lr = kStop; ctx.ctr = e1;
    depth = 0; CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    ctx.r[1] = warmStack; ctx.pc = b2;
    depth = 0; CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    ctx.pc = t1;
    depth = 0; CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    ctx.pc = e1;
    depth = 0; CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    ctx.r[1] = warmStack; ctx.pc = b1;
    depth = 0; CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));

    ctx.Reset(); ctx.pc = c1; ctx.lr = b2; ctx.r[3] = 5u;
    depth = 0;
    CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(ctx.pc == b2 && ex == PPCJitX64::EXIT_RETURN && steps == 2u && depth == 0 && ctx.r[3] == 7u);

    ctx.Reset(); ctx.pc = b1; ctx.lr = kStop; ctx.ctr = e1; ctx.r[1] = warmStack; ctx.r[3] = 100u;
    depth = 0;
    CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(ctx.pc == kStop && ex == PPCJitX64::EXIT_RETURN && depth == 0 && steps == 13u && ctx.r[3] == 120u);

    WriteBE32(mem1.data(), e1 + 0, EncAddi(3, 3, 7));
    jit.InvalidateRange(e1);
    ctx.Reset(); ctx.pc = b1; ctx.lr = kStop; ctx.ctr = e1; ctx.r[1] = warmStack; ctx.r[3] = 0u;
    depth = 0;
    CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(ctx.pc == e1 && depth == 0 && steps == 11u);
    CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(ctx.pc == kStop && depth == 0 && ctx.r[3] == 24u);

    const uint32_t lp1 = 0x80003000u, lp2 = 0x80003100u;
    WriteBE32(mem1.data(), lp1 + 0, EncAddi(3, 3, 1));
    WriteBE32(mem1.data(), lp1 + 4, EncB(lp1 + 4, lp2));
    WriteBE32(mem1.data(), lp2 + 0, EncB(lp2 + 0, lp1));
    ctx.Reset(); ctx.pc = lp2;
    depth = 0; jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth);
    ctx.Reset(); ctx.pc = lp1;
    depth = 0; CHECK(jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(steps >= PPCJitX64::kMaxBlockSteps && steps < PPCJitX64::kMaxBlockSteps + 64u);

    const uint32_t bailMmio = 0x80004000u, bailE4 = 0x80004100u;
    WriteBE32(mem1.data(), bailMmio + 0, EncLwz(3, 0, 4));
    WriteBE32(mem1.data(), bailMmio + 4, 0x4E800020u);
    WriteBE32(mem1.data(), bailE4 + 0, EncStw(3, 0, 4));
    WriteBE32(mem1.data(), bailE4 + 4, 0x4E800020u);
    ctx.Reset(); ctx.pc = bailMmio; ctx.r[4] = 0xCC002000u;
    depth = 0; CHECK(!jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(steps == 0 && ctx.pc == bailMmio);
    ctx.Reset(); ctx.pc = bailE4; ctx.r[4] = 0x800000E4u;
    depth = 0; CHECK(!jit.RunOrCompile(&ctx, mem1.data(), mem2.data(), disp.data(), (uint32_t)disp.size(), steps, ex, &depth));
    CHECK(steps == 0 && ctx.pc == bailE4);

    // 6. Test RunTexReplacePE blended fast path (peFastKind == 6: Z_ALWAYS_W + Blend45)
    gx->HandleBPRegister(0x40, (1u << 0) | (7u << 1) | (1u << 4));
    gx->HandleBPRegister(0x41, (1u << 0) | (1u << 3) | (1u << 4) | (5u << 5) | (4u << 8));
    gx->HandleBPRegister(0xF3, (7u << 16) | (7u << 19));
    gx->HandleBPRegister(0x00, 0u | (1u << 4));
    gx->HandleBPRegister(0x28, 0u | (1u << 6) | (7u << 7));
    gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
    gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
    gx->BuildQueuedState(st);
    CHECK(st.peFastKind == 6 && st.tevFastMode == GXCommandProcessor::TEV_REPLACE_TEX);
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0xFF000000u);
    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
    gx->stateDirty = true;
    rv0.sz = rv1.sz = rv2.sz = rv3.sz = 200.0f;
    gx->QueueTriangle(rv0, rv1, rv2);
    gx->QueueTriangle(rv0, rv2, rv3);
    gx->FlushRasterBatch();
    CHECK(gx->efbDepth24[5 * GXCommandProcessor::EFB_MAX_W + 5] == 200u);
    uint32_t blendedPx = gx->efbColor[2 * GXCommandProcessor::EFB_MAX_W + 8];
    CHECK((blendedPx >> 24) == 128u && (blendedPx & 0xFFu) == 50u);

    // 7. Test ExecuteEFBCopy YUYV packing & EFB clear
    gx->efbCopySrcX = 0; gx->efbCopySrcY = 0; gx->efbCopySrcW = 4; gx->efbCopySrcH = 1;
    gx->xfbCopyDstAddr = 0x80005000u; gx->xfbCopyStrideBytes = 8;
    gx->efbColor[0] = 0xFF000000u;
    gx->efbColor[1] = 0xFFFFFFFFu;
    gx->efbColor[2] = 0xFF00FF00u;
    gx->efbColor[3] = 0xFF0000FFu;
    gx->clearColor[0] = 10; gx->clearColor[1] = 20; gx->clearColor[2] = 30; gx->clearColor[3] = 40;
    gx->ExecuteEFBCopy((1u << 14) | (1u << 11));
    CHECK(gm1[0x5000 + 0] == 16 && gm1[0x5000 + 2] == 235 && gm1[0x5000 + 1] == 128 && gm1[0x5000 + 3] == 128);
    CHECK(gx->efbColor[0] == (10u | (20u << 8) | (30u << 16) | (40u << 24)));

    // 8. Test ModEngine ExecutePreHook single & multi hook paths
    ModEngine me;
    me.RegisterPreHook(0x800281A0u, [](PPCContext* c) { c->r[3] = 42u; return true; });
    CHECK(!me.ExecutePreHook(0x800281A4u, &ctx));
    CHECK(me.ExecutePreHook(0x800281A0u, &ctx) && ctx.r[3] == 42u);
    me.RegisterPreHook(0x80028200u, [](PPCContext* c) { c->r[3] = 99u; return true; });
    CHECK(me.ExecutePreHook(0x80028200u, &ctx) && ctx.r[3] == 99u);
    CHECK(!me.ExecutePreHook(0x80028300u, &ctx));

    // 9. Test GX BP Hardware Fog (0xEE..0xF2): ortho/persp, linear/exp/exp2/bexp/bexp2, zEnable=false
    gx->ResetState();
    gx->HandleBPRegister(0x41, (0u << 0) | (1u << 3) | (1u << 4)); // blend=0, colorUpdate=1, alphaUpdate=1
    gx->HandleBPRegister(0x40, (0u << 0) | (7u << 1) | (0u << 4)); // zEnable=0 (verify fog still computes Z)
    gx->HandleBPRegister(0xF3, (7u << 16) | (7u << 19));           // Alpha ALWAYS
    gx->HandleBPRegister(0x00, 0u | (1u << 4));                    // 1 stage, 1 color chan
    gx->HandleBPRegister(0x28, (7u << 3) | (0u << 7));             // no tex, ras0
    gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 10u | (1u << 19)); // RASC
    gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (5u << 4) | (1u << 19)); // RASA
    gx->HandleBPRegister(0xEE, EncodeFogFloat20(2.0f));            // A = 2.0
    gx->HandleBPRegister(0xF1, EncodeFogFloat20(0.5f) | (1u << 20) | (2u << 21)); // C = 0.5, ortho=1, linear=2
    gx->HandleBPRegister(0xF2, (200u << 16) | (100u << 8) | 50u);  // Fog RGB = (200, 100, 50)
    gx->BuildQueuedState(st);
    CHECK(st.peFastKind == GXCommandProcessor::PE_GENERIC);
    CHECK(st.fogProj && st.fogFsel == 2);
    CHECK(std::abs(st.fogA - 2.0f) < 1e-4f && std::abs(st.fogC - 0.5f) < 1e-4f);

    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00123456u);
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0u);
    for (auto* v : { &rv0, &rv1, &rv2, &rv3 }) {
        v->c[0] = 40; v->c[1] = 200; v->c[2] = 150; v->c[3] = 222;
        v->sz = 0.5f * 16777216.0f; // ze = 2.0 * 0.5 = 1.0 -> k = 0.5 -> midpoint RGBA(120, 150, 100, 222)
    }
    gx->stateDirty = true;
    gx->QueueTriangle(rv0, rv1, rv2);
    gx->QueueTriangle(rv0, rv2, rv3);
    gx->FlushRasterBatch();
    CHECK(gx->efbDepth24[5 * GXCommandProcessor::EFB_MAX_W + 5] == 0x00123456u); // zEnable=0 preserves EFB Z
    const uint32_t fogMidPx = gx->efbColor[5 * GXCommandProcessor::EFB_MAX_W + 5];
    CHECK((fogMidPx & 0xFFu) == 120u);
    CHECK(((fogMidPx >> 8) & 0xFFu) == 150u);
    CHECK(((fogMidPx >> 16) & 0xFFu) == 100u);
    CHECK((fogMidPx >> 24) == 222u); // alpha untouched by fog

    // Check exponential fog modes (4=exp, 5=exp2, 6=bexp, 7=bexp2) + perspective denominator guard
    const uint8_t srcPx[4] = { 40, 200, 150, 180 };
    uint8_t fogOut[4]{};
    st.fogFsel = 4; GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00800000u); // k=0.5 -> w = 1 - exp2(-4) = 15/16
    CHECK(fogOut[0] == (uint8_t)std::lround(40.0f / 16.0f + 200.0f * 15.0f / 16.0f));
    CHECK(fogOut[3] == 180u);
    st.fogFsel = 6; GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00800000u); // k=0.5 -> w = exp2(-4) = 1/16
    CHECK(fogOut[0] == (uint8_t)std::lround(40.0f * 15.0f / 16.0f + 200.0f / 16.0f));

    // Perspective mode: far=100, near=1, start=10, end=100 -> b_shft=2, b_mag=4236685, A=0.0028058, C=1/9
    gx->HandleBPRegister(0xEE, EncodeFogFloat20(0.0028058f));
    gx->HandleBPRegister(0xEF, 4236685u);
    gx->HandleBPRegister(0xF0, 2u);
    gx->HandleBPRegister(0xF1, EncodeFogFloat20(1.0f / 9.0f) | (0u << 20) | (2u << 21));
    gx->BuildQueuedState(st);
    GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0u); // near z=0 -> k=0 -> zero fog
    CHECK(fogOut[0] == 40u && fogOut[1] == 200u && fogOut[2] == 150u);
    GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00FFFFFFu); // far z -> full fog (200, 100, 50)
    CHECK(fogOut[0] >= 198u && fogOut[1] <= 102u && fogOut[2] <= 52u);
    gx->HandleBPRegister(0xEF, 100u); // denom <= 0 guard must saturate safely without NaN/crash
    gx->BuildQueuedState(st);
    GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00FFFFFFu);
    CHECK(fogOut[0] == 200u && fogOut[1] == 100u && fogOut[2] == 50u);

    std::puts("ALL_JIT_AND_GX_FAST_TESTS_PASSED");
    return 0;
}
