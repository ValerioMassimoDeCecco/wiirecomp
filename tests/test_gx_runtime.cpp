// Regression test del runtime GX: formati vertex, normali/luci, TEV, nebbia,
// texturing indiretto, copie EFB->XFB e supersampling interno.
// Verifica la matematica contro i valori documentati dell'hardware Flipper/Hollywood.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "wii_types.hpp"
#define private public
#include "gx_fifo.hpp"
#undef private

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

static uint32_t EncodeFogFloat20(float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    return (((u >> 31) & 1u) << 19) | (((u >> 23) & 0xFFu) << 11) | ((u >> 12) & 0x7FFu);
}
static void EncodeRGBA8Tile4x4(uint8_t* dst, const uint8_t rgba[16][4]) {
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const int p = y * 4 + x, idx = p * 2;
            dst[idx + 0] = rgba[p][3];
            dst[idx + 1] = rgba[p][0];
            dst[32 + idx + 0] = rgba[p][1];
            dst[32 + idx + 1] = rgba[p][2];
        }
    }
}
static uint32_t Pack11(int32_t v) { return (uint32_t)(v & 0x7FF); }
// RGBA6 EFB quantisation: keep 6 MSBs and replicate them into the low 2 bits.
static uint32_t Efb6(uint32_t px) {
    uint32_t out = 0;
    for (int i = 0; i < 4; ++i) {
        const uint32_t c = (px >> (i * 8)) & 0xFFu;
        out |= ((c & 0xFCu) | (c >> 6)) << (i * 8);
    }
    return out;
}

int main() {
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
    const int32_t ras1[4] = {255, 255, 255, 255};
    GXCommandProcessor::EvaluateTEVImpl(st, ras, ras1, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, fastOut);
    GXCommandProcessor::EvaluateTEVGeneric(st, ras, ras1, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, genOut);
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
    GXCommandProcessor::EvaluateTEVImpl(st, ras, ras1, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, l2Fast);
    GXCommandProcessor::EvaluateTEVGeneric(st, ras, ras1, [&](uint8_t s) { return st.stageTex[s]->rgba[0]; }, l2Gen);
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
    CHECK((gx->efbColor[5 * GXCommandProcessor::EFB_MAX_W + 5] >> 24) == ((l2Gen[3] & 0xFCu) | (l2Gen[3] >> 6))); // RGBA6 EFB alpha quantisation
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
    // Blend source RGBA(100,150,200,128) over opaque black -> (50,75,100,128),
    // quantised to RGBA6 EFB (6-bit channels replicated into the low bits).
    CHECK(blendedPx == 0x82654930u);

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
    // RGBA6 EFB quantises the clear colour (10,20,30,40) -> (8,20,28,40).
    CHECK(gx->efbColor[0] == 0x281C1408u);

    // 7b. EFB copy-to-texture formats (02.018): RGB565 / RGB5A3 / RGBA8 tiling + half-scale I8
    {
        auto SetEfb = [&](uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            gx->efbColor[(size_t)y * GXCommandProcessor::EFB_MAX_W + x] =
                (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
        };
        gx->efbCopySrcX = 0; gx->efbCopySrcY = 0; gx->efbCopySrcW = 4; gx->efbCopySrcH = 4;
        gx->xfbCopyDstAddr = 0x80006000u; gx->xfbCopyStrideBytes = 32;
        gx->efbPixelFormat = 1; // RGBA6 EFB
        for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 4; ++x) SetEfb(x, y, 0, 0, 0, 240);
        SetEfb(0, 0, 60, 0, 0, 240);
        SetEfb(1, 0, 0, 60, 0, 60);
        SetEfb(2, 0, 0, 0, 60, 240);
        SetEfb(3, 0, 60, 60, 60, 240);

        // RGB565 (target field 8 -> real format 4), 4x4 tile, 2 bytes/pixel big-endian
        gx->ExecuteEFBCopy(8u << 3);
        CHECK(gm1[0x6000 + 0] == 0x38 && gm1[0x6000 + 1] == 0x00);
        CHECK(gm1[0x6000 + 2] == 0x01 && gm1[0x6000 + 3] == 0xE0);
        CHECK(gm1[0x6000 + 4] == 0x00 && gm1[0x6000 + 5] == 0x07);
        CHECK(gm1[0x6000 + 6] == 0x39 && gm1[0x6000 + 7] == 0xE7);

        // RGB5A3 (target field 10 -> real 5): opaque 0x9C00 and translucent 0x1030
        gx->xfbCopyDstAddr = 0x80006400u;
        gx->ExecuteEFBCopy(10u << 3);
        CHECK(gm1[0x6400 + 0] == 0x9C && gm1[0x6400 + 1] == 0x00);
        CHECK(gm1[0x6400 + 2] == 0x10 && gm1[0x6400 + 3] == 0x30);

        // RGBA8 (target field 12 -> real 6): AR plane then GB plane per 4x4 tile
        gx->xfbCopyDstAddr = 0x80006800u;
        gx->ExecuteEFBCopy(12u << 3);
        CHECK(gm1[0x6800 + 0] == 243 && gm1[0x6800 + 1] == 60); // A,R of pixel 0 (6-bit expand)
        CHECK(gm1[0x6800 + 32] == 0 && gm1[0x6800 + 33] == 0);  // G,B of pixel 0

        // Half-scale I8 box filter (target field 2, intensity + auto_conv bits)
        gx->efbPixelFormat = 0; // RGB8 EFB: no 6-bit quantization
        gx->efbCopySrcW = 2; gx->efbCopySrcH = 2;
        gx->xfbCopyDstAddr = 0x80006C00u; gx->xfbCopyStrideBytes = 32;
        SetEfb(0, 0, 255, 255, 255, 255);
        SetEfb(1, 0, 0, 0, 0, 0);
        SetEfb(0, 1, 255, 255, 255, 255);
        SetEfb(1, 1, 0, 0, 0, 0);
        gx->ExecuteEFBCopy((2u << 3) | (1u << 9) | (1u << 15) | (1u << 16));
        CHECK(gm1[0x6C00] == 125); // avg RGB 127 -> I = (4096 + 220*127) >> 8
    }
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
    CHECK(fogMidPx == Efb6(120u | (150u << 8) | (100u << 16) | (222u << 24))); // RGBA6 EFB quantisation

    // Check exponential fog modes (4=exp, 5=exp2, 6=bexp, 7=bexp2) + perspective denominator guard
    const uint8_t srcPx[4] = { 40, 200, 150, 180 };
    uint8_t fogOut[4]{};
    st.fogFsel = 4; GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00800000u, 0); // k=0.5 -> w = 1 - exp2(-4) = 15/16
    CHECK(fogOut[0] == (uint8_t)std::lround(40.0f / 16.0f + 200.0f * 15.0f / 16.0f));
    CHECK(fogOut[3] == 180u);
    st.fogFsel = 6; GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00800000u, 0); // k=0.5 -> w = exp2(-4) = 1/16
    CHECK(fogOut[0] == (uint8_t)std::lround(40.0f * 15.0f / 16.0f + 200.0f / 16.0f));

    // Perspective mode: far=100, near=1, start=10, end=100 -> b_shft=2, b_mag=4236685, A=0.0028058, C=1/9
    gx->HandleBPRegister(0xEE, EncodeFogFloat20(0.0028058f));
    gx->HandleBPRegister(0xEF, 4236685u);
    gx->HandleBPRegister(0xF0, 2u);
    gx->HandleBPRegister(0xF1, EncodeFogFloat20(1.0f / 9.0f) | (0u << 20) | (2u << 21));
    gx->BuildQueuedState(st);
    GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0u, 0); // near z=0 -> k=0 -> zero fog
    CHECK(fogOut[0] == 40u && fogOut[1] == 200u && fogOut[2] == 150u);
    GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00FFFFFFu, 0); // far z -> full fog (200, 100, 50)
    CHECK(fogOut[0] >= 198u && fogOut[1] <= 102u && fogOut[2] <= 52u);
    gx->HandleBPRegister(0xEF, 100u); // denom <= 0 guard must saturate safely without NaN/crash
    gx->BuildQueuedState(st);
    GXCommandProcessor::ApplyFog(fogOut, srcPx, st, 0x00FFFFFFu, 0);
    CHECK(fogOut[0] == 200u && fogOut[1] == 100u && fogOut[2] == 50u);

    // Fog range adjustment LUT (BP 0xE8..0xED): center at x=0, K=1 -> ze scaled by sqrt(offset^2+1)
    gx->HandleBPRegister(0xEE, EncodeFogFloat20(2.0f));
    gx->HandleBPRegister(0xF0, 0u);
    gx->HandleBPRegister(0xF1, EncodeFogFloat20(0.5f) | (1u << 20) | (2u << 21));
    gx->HandleBPRegister(0xE8, 342u | (1u << 10));
    for (uint32_t r = 0xE9; r <= 0xED; ++r) gx->HandleBPRegister(r, (64u << 12) | 64u); // K = 1.0
    gx->BuildQueuedState(st);
    CHECK(st.fogRangeEnabled && std::abs(st.fogRangeCenter + 1.0f) < 1e-6f);
    uint8_t fogCenterPx[4], fogEdgePx[4];
    GXCommandProcessor::ApplyFog(fogCenterPx, srcPx, st, 0x00800000u, 0);   // offset 0 -> ze=1 -> w=0.5
    GXCommandProcessor::ApplyFog(fogEdgePx, srcPx, st, 0x00800000u, 639);   // offset ~2 -> ze>1 -> full fog
    CHECK(fogCenterPx[0] == 120u);
    CHECK(fogEdgePx[0] == 200u);
    gx->HandleBPRegister(0xE8, 342u); // disable again
    gx->BuildQueuedState(st);
    CHECK(!st.fogRangeEnabled);

    // 10. Test GX Indirect Texturing (02.015): BP decoding, passthrough parity, warp/shift/wrap/addPrev, bsa bump alpha, render
    gx->ResetState();
    CHECK(gx->numIndStages == 0 && gx->indIMask == 0xFF);
    CHECK(gx->indStages[0].texMap == 0 && gx->indMtx[0].scaleExp == 0 && gx->tevStages[0].indMtxSel == 0 && !gx->tevStages[0].indAddPrev);

    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (1u << 10) | (3u << 16));
    CHECK(gx->numTexGens == 2 && gx->numColorChans == 1 && gx->activeTevStages == 2 && gx->numIndStages == 3);
    gx->HandleBPRegister(0x06, Pack11(512) | (Pack11(-512) << 11) | (1u << 22));
    gx->HandleBPRegister(0x07, Pack11(-256) | (Pack11(64) << 11) | (0u << 22));
    gx->HandleBPRegister(0x08, Pack11(128) | (Pack11(-1) << 11) | (1u << 22));
    CHECK(gx->indMtx[0].m[0][0] == 512 && gx->indMtx[0].m[0][1] == -256 && gx->indMtx[0].m[0][2] == 128);
    CHECK(gx->indMtx[0].m[1][0] == -512 && gx->indMtx[0].m[1][1] == 64 && gx->indMtx[0].m[1][2] == -1);
    CHECK(gx->indMtx[0].scaleExp == 0);
    gx->HandleBPRegister(0x0C, Pack11(-1024) | (Pack11(0) << 11) | (2u << 22));
    gx->HandleBPRegister(0x0D, Pack11(1023) | (Pack11(256) << 11) | (2u << 22));
    gx->HandleBPRegister(0x0E, Pack11(0) | (Pack11(-128) << 11) | (0u << 22));
    CHECK(gx->indMtx[2].m[0][0] == -1024 && gx->indMtx[2].m[0][1] == 1023 && gx->indMtx[2].m[1][1] == 256 && gx->indMtx[2].m[1][2] == -128);
    CHECK(gx->indMtx[2].scaleExp == -7);
    gx->HandleBPRegister(0x0F, 0xA5u);
    CHECK(gx->indIMask == 0xA5u);
    gx->HandleBPRegister(0x15, 2u | (3u << 2) | (5u << 4) | (1u << 7) | (7u << 9) | (4u << 13) | (6u << 16) | (1u << 19) | (1u << 20));
    CHECK(gx->tevStages[5].indStage == 2 && gx->tevStages[5].indFmt == 3 && gx->tevStages[5].indBias == 5);
    CHECK(gx->tevStages[5].indAlphaSel == 1 && gx->tevStages[5].indMtxSel == 7 && gx->tevStages[5].indWrapS == 4 && gx->tevStages[5].indWrapT == 6);
    CHECK(gx->tevStages[5].indUtcLod && gx->tevStages[5].indAddPrev);
    gx->HandleBPRegister(0x25, 1u | (2u << 4) | (3u << 8) | (4u << 12));
    gx->HandleBPRegister(0x26, 5u | (6u << 4) | (7u << 8) | (8u << 12));
    CHECK(gx->indStages[0].scaleS == 1 && gx->indStages[0].scaleT == 2 && gx->indStages[1].scaleS == 3 && gx->indStages[1].scaleT == 4);
    CHECK(gx->indStages[2].scaleS == 5 && gx->indStages[2].scaleT == 6 && gx->indStages[3].scaleS == 7 && gx->indStages[3].scaleT == 8);
    gx->HandleBPRegister(0x27, (1u | (0u << 3)) | ((2u | (1u << 3)) << 6) | ((5u | (3u << 3)) << 12) | ((7u | (6u << 3)) << 18));
    CHECK(gx->indStages[0].texMap == 1 && gx->indStages[0].texCoord == 0 && gx->indStages[1].texMap == 2 && gx->indStages[1].texCoord == 1);
    CHECK(gx->indStages[2].texMap == 5 && gx->indStages[2].texCoord == 3 && gx->indStages[3].texMap == 7 && gx->indStages[3].texCoord == 6);

    gx->ResetState();
    CHECK(gx->numIndStages == 0 && gx->indIMask == 0xFF && !gx->tevStages[5].indAddPrev && gx->indMtx[2].scaleExp == 0 && gx->indStages[3].texMap == 0);

    // 10b. Zero-offset passthrough parity + numIndStages=0 guard
    uint8_t colorTex[16][4]{}, indTexNeutral[16][4]{}, indTexWarp[16][4]{};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const int p = y * 4 + x;
            colorTex[p][0] = (uint8_t)(20 + x * 50);
            colorTex[p][1] = (uint8_t)(30 + y * 50);
            colorTex[p][2] = (uint8_t)(40 + x * 20 + y * 20);
            colorTex[p][3] = 255u;
            indTexNeutral[p][0] = 0u; indTexNeutral[p][1] = 128u; indTexNeutral[p][2] = 128u; indTexNeutral[p][3] = 128u;
            indTexWarp[p][0] = 0u; indTexWarp[p][1] = 128u; indTexWarp[p][2] = 128u; indTexWarp[p][3] = 128u;
        }
    }
    EncodeRGBA8Tile4x4(gm1.data() + 0x3000, colorTex);
    EncodeRGBA8Tile4x4(gm1.data() + 0x3100, indTexNeutral);

    gx->HandleBPRegister(0x40, (1u << 0) | (7u << 1) | (1u << 4)); // Z ALWAYS + update
    gx->HandleBPRegister(0x41, (0u << 0) | (1u << 3) | (1u << 4)); // no blend, color+alpha update
    gx->HandleBPRegister(0xF3, (7u << 16) | (7u << 19));           // Alpha ALWAYS
    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (0u << 10));       // 2 texGens, 1 TEV stage, 0 indStages
    gx->HandleBPRegister(0x28, 0u | (0u << 3) | (1u << 6) | (7u << 7)); // stage0: tex0, tc0, enable=1, ras=NULL
    gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19)); // TEXC
    gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19)); // TEXA
    gx->HandleBPRegister(0x80, 0u);                                // tex0 clamp
    gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));      // tex0 4x4 RGBA8
    gx->HandleBPRegister(0x94, 0x80003000u >> 5);
    gx->HandleBPRegister(0x81, 0u);                                // tex1 clamp
    gx->HandleBPRegister(0x89, 3u | (3u << 10) | (6u << 20));      // tex1 4x4 RGBA8
    gx->HandleBPRegister(0x95, 0x80003100u >> 5);

    const float uTest[8] = {0.3f, 0.05f}, vTest[8] = {0.6f, 0.05f};
    uint8_t dirOut[4]{}, indZeroOut[4]{};
    gx->BuildQueuedState(st);
    CHECK(!st.hasIndirect && st.tevFastMode == GXCommandProcessor::TEV_REPLACE_TEX);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uTest, vTest, dirOut);
    CHECK(std::memcmp(dirOut, colorTex[2 * 4 + 1], 4) == 0);

    // Enable 1 indirect stage with neutral (128, 128) + ITB_ST (-128 bias -> 0 offset)
    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (0u << 10) | (1u << 16));
    gx->HandleBPRegister(0x27, 1u | (1u << 3)); // ind0: texMap1, tc1
    gx->HandleBPRegister(0x25, 0u);
    gx->HandleBPRegister(0x06, Pack11(512) | (Pack11(0) << 11) | (1u << 22));
    gx->HandleBPRegister(0x07, Pack11(0) | (Pack11(512) << 11) | (0u << 22));
    gx->HandleBPRegister(0x08, Pack11(0) | (Pack11(0) << 11) | (1u << 22)); // scaleExp = 0
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (3u << 4) | (1u << 9));    // stage0: ind0, ITF_8, ITB_ST, ITM_0
    gx->BuildQueuedState(st);
    CHECK(st.hasIndirect && st.tevFastMode == GXCommandProcessor::TEV_GENERIC && st.singleTexPtr == nullptr);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uTest, vTest, indZeroOut);
    CHECK(std::memcmp(indZeroOut, dirOut, 4) == 0);

    // Turning numIndStages=0 in GENMODE must restore fast path even with IND_CMD0 non-zero
    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (0u << 10) | (0u << 16));
    gx->BuildQueuedState(st);
    CHECK(!st.hasIndirect && st.tevFastMode == GXCommandProcessor::TEV_REPLACE_TEX);

    // 10c. Static indirect UV warp/shift (ITF_8, ITM_0, RAS1_SS scale, IND_IMASK, wrap, addPrev, dynamic ITM_S0)
    indTexWarp[0 * 4 + 0][3] = 192u; indTexWarp[0 * 4 + 0][2] = 192u; // (+64, +64)
    indTexWarp[1 * 4 + 1][3] = 192u; indTexWarp[1 * 4 + 1][2] = 128u; // (+64, 0)
    indTexWarp[2 * 4 + 2][3] = 255u; indTexWarp[2 * 4 + 2][2] = 64u;  // (+127, -64)
    indTexWarp[3 * 4 + 3][3] = 64u;  indTexWarp[3 * 4 + 3][2] = 64u;  // (-64, -64)
    EncodeRGBA8Tile4x4(gm1.data() + 0x3100, indTexWarp);
    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (0u << 10) | (1u << 16));
    // scaleExp = -5 -> sh = -8 -> +64 * 512 >> 8 = +128 in S17.7 = +1 texel
    // rawScale = -5 + 17 = 12 = 0 | (3 << 2) | (0 << 4) -> sa=0, sb=3, sc=0
    gx->HandleBPRegister(0x06, Pack11(512) | (Pack11(0) << 11) | (0u << 22));
    gx->HandleBPRegister(0x07, Pack11(0) | (Pack11(512) << 11) | (3u << 22));
    gx->HandleBPRegister(0x08, Pack11(0) | (Pack11(0) << 11) | (0u << 22));
    gx->BuildQueuedState(st);
    uint8_t warpOut[4]{};
    const float uBase0[8] = {0.05f, 0.05f}, vBase0[8] = {0.05f, 0.05f};
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[1 * 4 + 1], 4) == 0); // (0,0) + (+1,+1) = (1,1)

    // RAS1_SS scaleS=1, scaleT=1 halves (0.55, 0.55) -> ind(1,1) (+1, 0) instead of ind(2,2)
    const float uScale[8] = {0.05f, 0.55f}, vScale[8] = {0.05f, 0.55f};
    gx->HandleBPRegister(0x25, 1u | (1u << 4));
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uScale, vScale, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[0 * 4 + 1], 4) == 0); // (0,0) + (+1,0) = (1,0)
    gx->HandleBPRegister(0x25, 0u);

    // IND_IMASK masking out texMap 1 (bit 1 cleared) with bias=0 produces zero warp
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (0u << 4) | (1u << 9));
    gx->HandleBPRegister(0x0F, 0xFDu);
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[0 * 4 + 0], 4) == 0);
    gx->HandleBPRegister(0x0F, 0xFFu);

    // Wrap ITW_0 (6): zeroes base (3,3) -> (0,0) + (+1,+1) = (1,1)
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (3u << 4) | (1u << 9) | (6u << 13) | (6u << 16));
    gx->BuildQueuedState(st);
    const float uThree[8] = {0.8f, 0.05f}, vThree[8] = {0.8f, 0.05f};
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uThree, vThree, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[1 * 4 + 1], 4) == 0);

    // Wrap ITW_16 (5): 4.25 * 4 = 17 texels wraps mod 16 -> 1 texel (with zero offset)
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (0u << 4) | (0u << 9) | (5u << 13) | (5u << 16));
    gx->BuildQueuedState(st);
    const float uWrap16[8] = {4.25f, 0.0f}, vWrap16[8] = {4.05f, 0.0f};
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uWrap16, vWrap16, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[0 * 4 + 1], 4) == 0);

    // Chained addPrev (2 stages): stage0 (0,0) + (+1,+1) = (1,1); stage1 ITW_0 + addPrev + (+1,+1) = (2,2)
    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (1u << 10) | (1u << 16));
    gx->HandleBPRegister(0x28, (0u | (0u << 3) | (0u << 6) | (7u << 7)) | ((0u | (0u << 3) | (1u << 6) | (7u << 7)) << 12));
    gx->HandleBPRegister(0xC2, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
    gx->HandleBPRegister(0xC3, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (3u << 4) | (1u << 9));
    gx->HandleBPRegister(0x11, 0u | (0u << 2) | (3u << 4) | (1u << 9) | (6u << 13) | (6u << 16) | (1u << 20));
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[2 * 4 + 2], 4) == 0);

    // Dynamic ITM_S0 (mtxSel=5): u=0.55 (2.2 texels = 281 S17.7), ind=128 (ITF_8, bias=0), scaleExp=0 -> 281 + (281*128>>8) = 421 -> texel 3
    gx->HandleBPRegister(0x00, 2u | (1u << 4) | (0u << 10) | (1u << 16));
    gx->HandleBPRegister(0x06, 1u << 22);
    gx->HandleBPRegister(0x07, 0u);
    gx->HandleBPRegister(0x08, 1u << 22); // scaleExp = 0
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (0u << 4) | (5u << 9)); // ITM_S0
    gx->HandleBPRegister(0x28, 0u | (0u << 3) | (1u << 6) | (7u << 7));
    gx->BuildQueuedState(st);
    const float uDyn[8] = {0.55f, 0.55f}, vDyn[8] = {0.55f, 0.55f};
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uDyn, vDyn, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[3 * 4 + 3], 4) == 0);
    // Dynamic ITM_T0 (mtxSel=9): ind(2,2) B=64 -> 281 + (281*64>>8) = 351 -> texel 2
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (0u << 4) | (9u << 9));
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uDyn, vDyn, warpOut);
    CHECK(std::memcmp(warpOut, colorTex[2 * 4 + 2], 4) == 0);

    // 10d. bsa bump alpha modulation (ITF_3, ITF_4, ITF_5, ITBA_S, GX_ALPHA_BUMP & GX_ALPHA_BUMP_N)
    indTexWarp[0][3] = (1u << 5) | 20u; // 5-bit bump alpha = 20 -> 20 << 3 = 160; norm = 160 | (160 >> 5) = 165
    EncodeRGBA8Tile4x4(gm1.data() + 0x3100, indTexWarp);
    gx->HandleBPRegister(0x28, 0u | (0u << 3) | (1u << 6) | (5u << 7)); // rasChan = 5 (GX_ALPHA_BUMP)
    gx->HandleBPRegister(0xC0, (15u << 12) | (8u << 8) | (10u << 4) | 15u | (1u << 19)); // TEXC * RASC
    gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (5u << 4) | (1u << 19)); // RASA
    gx->HandleBPRegister(0x10, 0u | (3u << 2) | (0u << 4) | (1u << 7) | (0u << 9)); // ITF_3, ITBA_S, ITM_OFF
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(warpOut[3] == 160u);
    CHECK(warpOut[0] == (uint8_t)(((colorTex[0][0] * 160 + 128) * 257) >> 16));
    gx->HandleBPRegister(0x28, 0u | (0u << 3) | (1u << 6) | (6u << 7)); // rasChan = 6 (GX_ALPHA_BUMP_N)
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(warpOut[3] == 165u);
    // Verify ITF_5 (1) and ITF_4 (2) bump alpha extraction: low 3 bits = 4 -> 128; low 4 bits = 4 -> 64
    gx->HandleBPRegister(0x28, 0u | (0u << 3) | (1u << 6) | (5u << 7));
    gx->HandleBPRegister(0x10, 0u | (1u << 2) | (0u << 4) | (1u << 7) | (0u << 9));
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(warpOut[3] == 128u);
    gx->HandleBPRegister(0x10, 0u | (2u << 2) | (0u << 4) | (1u << 7) | (0u << 9));
    gx->BuildQueuedState(st);
    GXCommandProcessor::EvaluateTEV(st, ras, ras1, uBase0, vBase0, warpOut);
    CHECK(warpOut[3] == 64u);

    // 10e. Full QueueTriangle / FlushRasterBatch indirect textured triangle render
    indTexWarp[0][3] = 192u; indTexWarp[0][2] = 192u; // (+1, +1) texels at ind(0,0)
    EncodeRGBA8Tile4x4(gm1.data() + 0x3100, indTexWarp);
    gx->HandleBPRegister(0x28, 0u | (0u << 3) | (1u << 6) | (7u << 7));
    gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
    gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
    gx->HandleBPRegister(0x06, Pack11(512) | (Pack11(0) << 11) | (0u << 22));
    gx->HandleBPRegister(0x07, Pack11(0) | (Pack11(512) << 11) | (3u << 22));
    gx->HandleBPRegister(0x08, Pack11(0) | (Pack11(0) << 11) | (0u << 22)); // scaleExp = -5
    gx->HandleBPRegister(0x10, 0u | (0u << 2) | (3u << 4) | (1u << 9));    // ITF_8, ITB_ST, ITM_0
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0u);
    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
    RasterVertex irv[4]{};
    irv[0].sx = 0.0f;  irv[0].sy = 0.0f;  irv[0].sz = 100.0f; irv[0].invW = 1.0f; irv[0].u[0] = 0.3f; irv[0].v[0] = 0.3f; irv[0].u[1] = 0.0f; irv[0].v[1] = 0.0f;
    irv[1].sx = 12.0f; irv[1].sy = 0.0f;  irv[1].sz = 100.0f; irv[1].invW = 1.0f; irv[1].u[0] = 0.3f; irv[1].v[0] = 0.3f; irv[1].u[1] = 1.0f; irv[1].v[1] = 0.0f;
    irv[2].sx = 12.0f; irv[2].sy = 12.0f; irv[2].sz = 100.0f; irv[2].invW = 1.0f; irv[2].u[0] = 0.3f; irv[2].v[0] = 0.3f; irv[2].u[1] = 1.0f; irv[2].v[1] = 1.0f;
    irv[3].sx = 0.0f;  irv[3].sy = 12.0f; irv[3].sz = 100.0f; irv[3].invW = 1.0f; irv[3].u[0] = 0.3f; irv[3].v[0] = 0.3f; irv[3].u[1] = 0.0f; irv[3].v[1] = 1.0f;
    gx->stateDirty = true;
    gx->QueueTriangle(irv[0], irv[1], irv[2]);
    gx->QueueTriangle(irv[0], irv[2], irv[3]);
    gx->FlushRasterBatch();
    auto PackRGBA8 = [](const uint8_t c[4]) -> uint32_t {
        return (uint32_t)c[0] | ((uint32_t)c[1] << 8) | ((uint32_t)c[2] << 16) | ((uint32_t)c[3] << 24);
    };
    CHECK(gx->efbColor[1 * GXCommandProcessor::EFB_MAX_W + 1] == Efb6(PackRGBA8(colorTex[2 * 4 + 2])));   // base (1,1) + (+1,+1)
    CHECK(gx->efbColor[10 * GXCommandProcessor::EFB_MAX_W + 10] == Efb6(PackRGBA8(colorTex[0 * 4 + 0]))); // base (1,1) + (-1,-1)

    // Perspective indirect triangle check (verifies perspSpanOk + EmitLinearSpan !rowFp path)
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0u);
    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
    irv[1].invW = 0.5f; irv[2].invW = 0.5f;
    gx->stateDirty = true;
    gx->QueueTriangle(irv[0], irv[1], irv[2]);
    gx->QueueTriangle(irv[0], irv[2], irv[3]);
    gx->FlushRasterBatch();
    CHECK(gx->efbColor[1 * GXCommandProcessor::EFB_MAX_W + 1] == Efb6(PackRGBA8(colorTex[2 * 4 + 2])));
    CHECK(gx->efbColor[10 * GXCommandProcessor::EFB_MAX_W + 10] == Efb6(PackRGBA8(colorTex[0 * 4 + 0])));

    // 11. Vertex normals, normal matrix and hardware lighting (02.009..02.011)
    gx->ResetState();
    gx->vcdLo[0] = (1u << 9) | (1u << 11) | (1u << 13);              // direct pos/nrm/col0
    gx->vatA[0] = 1u | (4u << 1) | (1u << 10) | (1u << 14);          // pos f32x3, nrm s8x3, col RGB8
    gx->vtxFmtCache[0].dirty = true;
    {
        const auto& L = gx->GetVtxFmtLayout(0);
        CHECK(L.byteSize == 18 && L.posOff == 0 && L.nrmOff == 12 && L.col0Off == 15);
    }
    auto SetXfFloat = [&](uint32_t idx, float v) {
        uint32_t u; std::memcpy(&u, &v, 4); gx->xfMem[idx] = u;
    };
    auto SetIdentityNrm = [&]() {
        const float rows[9] = {1,0,0, 0,1,0, 0,0,1};
        for (int i = 0; i < 9; ++i) SetXfFloat(0x400 + i, rows[i]);
    };
    SetIdentityNrm();
    gx->xfColorChan[0] = (1u << 1) | (1u << 2) | (2u << 7); // lighting, light0, ambient reg, diffuse clamp
    gx->xfColorChan[1] = 1; gx->xfColorChan[2] = 1; gx->xfColorChan[3] = 1;
    gx->xfAmbColor[0] = 0x00000000u;
    gx->xfMatColor[0] = 0xFFFFFFFFu;
    gx->xfMem[0x600 + 3] = 0x204060FFu; // light0 RGBA
    SetXfFloat(0x600 + 10, 0.0f); SetXfFloat(0x600 + 11, 0.0f); SetXfFloat(0x600 + 12, 1000000.0f);
    SetXfFloat(0x600 + 13, 0.0f); SetXfFloat(0x600 + 14, 0.0f); SetXfFloat(0x600 + 15, -1.0f);
    gx->HandleBPRegister(0x40, 7u << 1);   // z test off
    gx->HandleBPRegister(0x00, 1u << 4);   // 1 TEV stage, 1 color channel
    auto WriteF32BE = [](uint8_t* p, float v) {
        uint32_t u; std::memcpy(&u, &v, 4);
        p[0] = (uint8_t)(u >> 24); p[1] = (uint8_t)(u >> 16); p[2] = (uint8_t)(u >> 8); p[3] = (uint8_t)u;
    };
    uint8_t verts[3 * 18]{};
    const float pos[3][3] = {{0,0,0}, {10,0,0}, {0,10,0}};
    for (int i = 0; i < 3; ++i) {
        uint8_t* v = verts + i * 18;
        WriteF32BE(v + 0, pos[i][0]); WriteF32BE(v + 4, pos[i][1]); WriteF32BE(v + 8, pos[i][2]);
        v[12] = 64; v[13] = 0; v[14] = 0; // normal (1,0,0), s8/64
        v[15] = 255; v[16] = 0; v[17] = 0;
    }
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0u);
    std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
    gx->stateDirty = true;
    gx->EmitDrawPrimitive(0x90, 0, 3, verts);
    gx->FlushRasterBatch();
    CHECK(gx->efbColor[1 * GXCommandProcessor::EFB_MAX_W + 1] == 0xFF000000u); // dot(n,light)=0
    // Normal matrix maps normal x -> z, so diffuse becomes 1 and the light color reaches the EFB
    const float rows[9] = {0,0,0, 0,0,0, 1,0,0};
    for (int i = 0; i < 9; ++i) SetXfFloat(0x400 + i, rows[i]);
    std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0u);
    gx->stateDirty = true;
    gx->EmitDrawPrimitive(0x90, 0, 3, verts);
    gx->FlushRasterBatch();
    CHECK(gx->efbColor[1 * GXCommandProcessor::EFB_MAX_W + 1] == Efb6(31u | (63u << 8) | (95u << 16) | (255u << 24)));

    // 12. Optional internal supersampling (02.020): 2x EFB, box-downsample on XFB copy
    gx->SetInternalScale(2);
    CHECK(gx->GetInternalScale() == 2);
    CHECK(gx->efbW == 2 * GXCommandProcessor::EFB_MAX_W);
    CHECK(gx->efbH == 2 * GXCommandProcessor::EFB_MAX_H);
    auto SetSup = [&](uint32_t x, uint32_t y, uint8_t r) {
        gx->efbColor[(size_t)y * gx->efbW + x] = (uint32_t)r | 0xFF000000u;
    };
    SetSup(0, 0, 0); SetSup(1, 0, 100); SetSup(0, 1, 200); SetSup(1, 1, 60);              // avg 90
    for (uint32_t y = 0; y < 2; ++y) for (uint32_t x = 2; x < 4; ++x) SetSup(x, y, 255);  // avg 255
    gx->efbCopySrcX = 0; gx->efbCopySrcY = 0; gx->efbCopySrcW = 2; gx->efbCopySrcH = 1;
    gx->xfbCopyDstAddr = 0x80007000u; gx->xfbCopyStrideBytes = 4;
    gx->ExecuteEFBCopy(1u << 14);
    CHECK(gm1[0x7000 + 0] == 16 + ((66 * 90 + 128) >> 8));
    CHECK(gm1[0x7000 + 2] == 16 + ((66 * 255 + 128) >> 8));
    gx->SetInternalScale(1);
    CHECK(gx->GetInternalScale() == 1 && gx->efbW == GXCommandProcessor::EFB_MAX_W);
    CHECK(gx->efbColor[0] == 0xFF000000u);

    // 13. F2: mipmap selection + LOD bias (G3)
    {
        // 13a. TX_SETMODE0/1 BP decode for all 8 maps (4..7 live at 0xA0..0xA7)
        gx->ResetState();
        for (uint8_t m = 0; m < 8; ++m) {
            const uint8_t reg0 = (m < 4) ? (uint8_t)(0x80 + m) : (uint8_t)(0xA0 + (m - 4));
            const uint8_t reg1 = (m < 4) ? (uint8_t)(0x84 + m) : (uint8_t)(0xA4 + (m - 4));
            const int8_t bias = (m == 0) ? (int8_t)-3 : (int8_t)(m * 7 - 20);
            const uint32_t val0 = 2u | (1u << 2) | (1u << 4) | (2u << 5) | (1u << 7) |
                                  (1u << 8) | ((uint32_t)(uint8_t)bias << 9) | (2u << 19) | (1u << 21);
            gx->HandleBPRegister(reg0, val0);
            const auto& tx = gx->textures[m];
            CHECK(tx.wrapS == 2 && tx.wrapT == 1);
            CHECK(tx.magFilter == 1 && tx.mipmapFilter == 2 && tx.minFilter == 1);
            CHECK(tx.diagLod && tx.lodBias == bias && tx.maxAniso == 2 && tx.lodClamp);
            const uint32_t minL = (uint32_t)m + 1, maxL = 0x10u + m * 3;
            gx->HandleBPRegister(reg1, minL | (maxL << 8));
            CHECK(tx.minLod == minL && tx.maxLod == maxL);
        }
        CHECK(gx->textures[0].lodBias == -3 && gx->textures[4].lodBias == (int8_t)8);

        // 13b. Mip chain decode for 4x4 RGBA8 (levels 4x4, 2x2, 1x1; 64B each)
        auto FillUniform = [](uint8_t tex[16][4], uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            for (int i = 0; i < 16; ++i) {
                tex[i][0] = r; tex[i][1] = g; tex[i][2] = b; tex[i][3] = a;
            }
        };
        uint8_t lvl0[16][4], lvl1[16][4], lvl2[16][4];
        FillUniform(lvl0, 200, 10, 20, 255);
        FillUniform(lvl1, 100, 30, 40, 255);
        FillUniform(lvl2, 50, 60, 70, 80);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4000, lvl0);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4040, lvl1);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4080, lvl2);
        gx->texCache.clear();
        gx->SetTextureFilterEnabled(true);
        gx->HandleBPRegister(0x80, 0u | (1u << 4) | (2u << 5) | (1u << 7));
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x94, 0x80004000u >> 5);
        CHECK(gx->textures[0].addr == 0x4000u);
        const auto& c0 = gx->GetDecodedTexture(0);
        CHECK(c0.addr == 0x4000u && c0.width == 4 && c0.height == 4 && c0.byteLen == 64);
        CHECK(c0.mips.size() == 2);
        CHECK(c0.mips[0].width == 2 && c0.mips[0].height == 2 && c0.mips[0].offset == 64 && c0.mips[0].byteLen == 64);
        CHECK(c0.mips[1].width == 1 && c0.mips[1].height == 1 && c0.mips[1].offset == 128 && c0.mips[1].byteLen == 64);
        CHECK(c0.rgba[0] == PackRGBA8(lvl0[0]));
        CHECK(c0.mips[0].rgba[0] == PackRGBA8(lvl1[0]));
        CHECK(c0.mips[1].rgba[0] == PackRGBA8(lvl2[0]));
        const auto& c0b = gx->GetDecodedTexture(0);
        CHECK(&c0b == &c0);
        // Config changes produce distinct decode entries.
        gx->HandleBPRegister(0x84, 0x10u << 8);
        const auto& cOne = gx->GetDecodedTexture(0);
        CHECK(&cOne != &c0 && cOne.maxLod == 0x10 && cOne.mips.size() == 1);
        gx->HandleBPRegister(0x80, 0u);
        const auto& cNone = gx->GetDecodedTexture(0);
        CHECK(cNone.mipmapFilter == 0 && cNone.mips.empty());
        // Per-mip signature invalidation.
        gx->HandleBPRegister(0x80, 0u | (1u << 4) | (2u << 5) | (1u << 7));
        gx->HandleBPRegister(0x84, 0x20u << 8);
        const auto& cBase = gx->GetDecodedTexture(0);
        CHECK(cBase.mips.size() == 2);
        uint8_t lvl1b[16][4]; FillUniform(lvl1b, 11, 22, 33, 44);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4040, lvl1b);
        const auto& cM1 = gx->GetDecodedTexture(0);
        CHECK(&cM1 != &cBase && cM1.mips.size() == 2 && cM1.mips[0].rgba[0] == PackRGBA8(lvl1b[0]));
        uint8_t lvl2b[16][4]; FillUniform(lvl2b, 55, 66, 77, 88);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4080, lvl2b);
        const auto& cM2 = gx->GetDecodedTexture(0);
        CHECK(&cM2 != &cM1 && cM2.mips[1].rgba[0] == PackRGBA8(lvl2b[0]));
        EncodeRGBA8Tile4x4(gm1.data() + 0x4040, lvl1);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4080, lvl2);
        // Guest truncation: non-power-of-two 0xFFD0 window makes the next mip's
        // 64-byte span exceed the end of memory (no wrapped fallback inside the 0x80 window).
        {
            std::vector<uint8_t> tiny(0xFFD0, 0);
            gx->BindMemory(tiny.data(), tiny.size(), gm2.data(), gm2.size(), nullptr);
            gx->texCache.clear();
            gx->textures[0].addr = 0x8000FF40u;
            const auto& ct1 = gx->GetDecodedTexture(0);
            CHECK(ct1.mips.size() == 1 && ct1.mips[0].offset == 64);
            gx->textures[0].addr = 0x8000FF80u;
            const auto& ct0 = gx->GetDecodedTexture(0);
            CHECK(ct0.mips.empty());
            gx->BindMemory(gm1.data(), gm1.size(), gm2.data(), gm2.size(), nullptr);
            gx->texCache.clear();
        }

        // 13c. GX_CopyTex overlap invalidation includes every decoded mip span.
        gx->HandleBPRegister(0x80, 0u | (1u << 4) | (2u << 5) | (1u << 7));
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x94, 0x80004000u >> 5);
        const auto& cCopy = gx->GetDecodedTexture(0);
        CHECK(cCopy.addr == 0x4000u && cCopy.mips.size() == 2);
        auto CacheHas4000 = [&]() {
            for (const auto& kv : gx->texCache) if (kv.second->addr == 0x4000u) return true;
            return false;
        };
        gx->efbCopySrcX = 0; gx->efbCopySrcY = 0; gx->efbCopySrcW = 4; gx->efbCopySrcH = 4;
        gx->efbPixelFormat = 1;
        gx->xfbCopyDstAddr = 0x4C00u; gx->xfbCopyStrideBytes = 64;
        gx->ExecuteEFBCopy(12u << 3);
        CHECK(CacheHas4000());
        gx->HandleBPRegister(0x4B, 0x4080u >> 5);
        CHECK(gx->xfbCopyDstAddr == 0x4080u);
        gx->ExecuteEFBCopy(12u << 3);
        CHECK(!CacheHas4000());
        // The overlapping copy wrote EFB bytes over mip level 2 in guest memory.
        EncodeRGBA8Tile4x4(gm1.data() + 0x4080, lvl2);
        gx->texCache.clear();

        // 13d. BuildQueuedState captures full sampler config and anyMip flags.
        const uint32_t mode0Common = 0u | (1u << 4) | (1u << 5) | (1u << 7);
        gx->HandleBPRegister(0x80, mode0Common);
        gx->HandleBPRegister(0x81, mode0Common);
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->HandleBPRegister(0x85, 0x20u << 8);
        gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x89, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x94, 0x80004000u >> 5);
        gx->HandleBPRegister(0x95, 0x80004000u >> 5);
        gx->HandleBPRegister(0x00, 2u | (1u << 4) | (1u << 10));
        gx->HandleBPRegister(0x28, (0u | (1u << 6) | (7u << 7)) |
                                   ((1u | (1u << 6) | (7u << 7)) << 12));
        gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
        gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
        gx->HandleBPRegister(0xC2, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
        gx->HandleBPRegister(0xC3, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
        gx->BuildQueuedState(st);
        CHECK(st.singleTexPtr != nullptr && st.singleTexMipmapFilter == 1);
        CHECK(st.singleTexMinLod == 0 && st.singleTexMaxLod == 0x20);
        CHECK(st.anyMip && st.textureFilterEnabled);
        // Different lod_bias on map 1 (same decoded texture pointer) disables the fast state.
        gx->HandleBPRegister(0x81, mode0Common | (2u << 9));
        gx->BuildQueuedState(st);
        CHECK(st.singleTexPtr == nullptr && st.anyMip);
        gx->HandleBPRegister(0x81, mode0Common);
        gx->BuildQueuedState(st);
        CHECK(st.singleTexPtr != nullptr && st.anyMip);
        gx->SetTextureFilterEnabled(false);
        gx->BuildQueuedState(st);
        CHECK(!st.anyMip && !st.textureFilterEnabled);
        gx->SetTextureFilterEnabled(true);
        // mipmapFilter None clears anyMip while keeping singleTexPtr.
        gx->HandleBPRegister(0x80, 0u | (1u << 4) | (1u << 7));
        gx->HandleBPRegister(0x81, 0u | (1u << 4) | (1u << 7));
        gx->BuildQueuedState(st);
        CHECK(!st.anyMip && st.singleTexPtr != nullptr);

        // 13e. EvaluateTEV: 6-arg fallback, derivative selection, bias, clamps, disabled/none.
        gx->ResetState();
        gx->SetTextureFilterEnabled(true);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4000, lvl0);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4040, lvl1);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4080, lvl2);
        gx->texCache.clear();
        gx->HandleBPRegister(0x40, 7u << 1);
        gx->HandleBPRegister(0x41, (1u << 3) | (1u << 4));
        gx->HandleBPRegister(0xF3, (7u << 16) | (7u << 19));
        gx->HandleBPRegister(0x00, 1u | (1u << 4));
        gx->HandleBPRegister(0x28, (1u << 6) | (7u << 7));
        gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
        gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
        gx->HandleBPRegister(0x80, 0u | (1u << 5)); // point mip filter, nearest mag/min
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x94, 0x80004000u >> 5);
        gx->BuildQueuedState(st);
        CHECK(st.anyMip && st.stageTex[0] != nullptr && st.stageTex[0]->mips.size() == 2);
        const float uT[8] = {0.5f, 0.5f}, vT[8] = {0.5f, 0.5f};
        float duDx[8] = {}, dvDx[8] = {}, duDy[8] = {}, dvDy[8] = {};
        uint8_t out[4]{};
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, out);
        CHECK(std::memcmp(out, lvl0[0], 4) == 0);
        gx->HandleBPRegister(0x84, 0x10u | (0x20u << 8));
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, out);
        CHECK(std::memcmp(out, lvl1[0], 4) == 0);
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->BuildQueuedState(st);
        duDx[0] = 0.75f; // width 4 * 0.75 = 3.0 -> LOD 24 (1.5)
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        CHECK(std::memcmp(out, lvl2[0], 4) == 0); // point mip rounds 1.5 -> level 2
        gx->HandleBPRegister(0x80, 0u | (2u << 5));
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        const uint8_t blendExpected[4] = {75, 45, 55, 167};
        CHECK(std::memcmp(out, blendExpected, 4) == 0);
        // Bias is signed s2.5, shifted right once into LOD s28.4.
        gx->HandleBPRegister(0x80, 0u | (1u << 5) | (0xF0u << 9)); // bias -16 -> -8 LOD units
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        CHECK(std::memcmp(out, lvl1[0], 4) == 0); // 24 - 8 = 16 -> mip 1
        duDx[0] = 0.5f; // raw LOD 16
        gx->HandleBPRegister(0x80, 0u | (1u << 5) | (0x10u << 9)); // bias +16 -> +8 LOD units
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        CHECK(std::memcmp(out, lvl2[0], 4) == 0); // 16 + 8 = 24 -> mip 2
        // max_lod clamp keeps both mips decoded (0x11 -> 2 mips) and clamps raw 24 -> 17 -> mip 1.
        duDx[0] = 0.75f;
        gx->HandleBPRegister(0x80, 0u | (1u << 5));
        gx->HandleBPRegister(0x84, 0x11u << 8);
        gx->BuildQueuedState(st);
        CHECK(st.stageTex[0] != nullptr && st.stageTex[0]->mips.size() == 2);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        CHECK(std::memcmp(out, lvl1[0], 4) == 0);
        // min_lod clamp on zero gradient (raw -2032 -> 32 -> mip 2).
        gx->HandleBPRegister(0x84, 0x20u | (0x20u << 8));
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, out);
        CHECK(std::memcmp(out, lvl2[0], 4) == 0);
        gx->HandleBPRegister(0x84, 0x20u << 8);
        // WII_TEX_FILTER=nearest / filtering disabled keeps legacy point level 0.
        gx->SetTextureFilterEnabled(false);
        gx->BuildQueuedState(st);
        CHECK(!st.anyMip && !st.textureFilterEnabled);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        CHECK(std::memcmp(out, lvl0[0], 4) == 0);
        gx->SetTextureFilterEnabled(true);
        // mipmapFilter None keeps anyMip false and legacy point-sampled level 0 even with
        // linear mag/min bits and nonzero derivatives.
        gx->HandleBPRegister(0x80, 0u | (1u << 4) | (1u << 7));
        gx->BuildQueuedState(st);
        CHECK(!st.anyMip);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uT, vT, duDx, dvDx, duDy, dvDy, out);
        CHECK(std::memcmp(out, lvl0[0], 4) == 0);

        // 13f. Indirect path: indirect map mip selection and main stage mip selection.
        EncodeRGBA8Tile4x4(gm1.data() + 0x4000, colorTex);
        auto FillInd = [](uint8_t tex[16][4], uint8_t a, uint8_t b) {
            for (int i = 0; i < 16; ++i) {
                tex[i][0] = 0; tex[i][1] = 128; tex[i][2] = b; tex[i][3] = a;
            }
        };
        uint8_t indL0[16][4], indL1[16][4], indL2[16][4];
        FillInd(indL0, 130, 126); // (+1, -1) S17.7 texels with scaleExp 0
        FillInd(indL1, 130, 130); // (+1, +1)
        FillInd(indL2, 126, 130); // (-1, +1)
        EncodeRGBA8Tile4x4(gm1.data() + 0x4400, indL0);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4440, indL1);
        EncodeRGBA8Tile4x4(gm1.data() + 0x4480, indL2);
        gx->texCache.clear();
        // map0: repeat, mipmaps off, main pattern plus decoded mip colors at 0x4040/0x4080.
        gx->HandleBPRegister(0x80, 1u | (1u << 2));
        gx->HandleBPRegister(0x84, 0u);
        gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x94, 0x80004000u >> 5);
        // map1: indirect texture, point mipmaps, 4x4 RGBA8 at 0x4400.
        gx->HandleBPRegister(0x81, 0u | (1u << 5));
        gx->HandleBPRegister(0x85, 0x20u << 8);
        gx->HandleBPRegister(0x89, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x95, 0x80004400u >> 5);
        gx->HandleBPRegister(0x00, 2u | (1u << 4) | (1u << 16)); // 2 texgens, 1 ind stage
        gx->HandleBPRegister(0x27, 1u | (1u << 3));              // ind0: map1, tc1
        gx->HandleBPRegister(0x25, 0u);
        gx->HandleBPRegister(0x06, Pack11(512) | (Pack11(0) << 11) | (1u << 22));
        gx->HandleBPRegister(0x07, Pack11(0) | (Pack11(512) << 11) | (0u << 22));
        gx->HandleBPRegister(0x08, Pack11(0) | (Pack11(0) << 11) | (1u << 22)); // scaleExp = 0
        gx->HandleBPRegister(0x10, 0u | (0u << 2) | (3u << 4) | (1u << 9));    // ITF_8, ITB_ST, ITM_0
        gx->BuildQueuedState(st);
        CHECK(st.hasIndirect && st.anyMip && st.singleTexPtr == nullptr);
        CHECK(st.indTex[0] != nullptr && st.indTex[0]->mips.size() == 2);
        const float uIndT[8] = {0.125f, 0.125f}, vIndT[8] = {0.125f, 0.125f};
        const float zero8[8] = {};
        uint8_t indOut[4]{};
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uIndT, vIndT, zero8, zero8, zero8, zero8, indOut);
        CHECK(std::memcmp(indOut, colorTex[3 * 4 + 1], 4) == 0); // ind level0 => (+1,-1)
        float dIndU[8] = {}, dIndV[8] = {}, dIndUy[8] = {}, dIndVy[8] = {};
        dIndU[1] = 0.75f; // indirect width 4 * 0.75 -> LOD 24 -> mip 2 (-1,+1)
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uIndT, vIndT, dIndU, dIndV, dIndUy, dIndVy, indOut);
        CHECK(std::memcmp(indOut, colorTex[1 * 4 + 3], 4) == 0);
        gx->HandleBPRegister(0x81, 0u | (2u << 5)); // linear mip -> warp dS=0, dT=+1
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uIndT, vIndT, dIndU, dIndV, dIndUy, dIndVy, indOut);
        CHECK(std::memcmp(indOut, colorTex[1 * 4 + 0], 4) == 0);
        // Main stage mip selection through the indirect path.
        gx->HandleBPRegister(0x80, 1u | (1u << 2) | (1u << 5));
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->HandleBPRegister(0x81, 0u); // indirect map back to non-mip level 0
        gx->BuildQueuedState(st);
        CHECK(st.hasIndirect && st.anyMip);
        float dMainU[8] = {}, dMainV[8] = {}, dMainUy[8] = {}, dMainVy[8] = {};
        dMainU[0] = 0.75f;
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uIndT, vIndT, dMainU, dMainV, dMainUy, dMainVy, indOut);
        CHECK(std::memcmp(indOut, lvl2[0], 4) == 0);
        gx->HandleBPRegister(0x80, 1u | (1u << 2) | (2u << 5));
        gx->BuildQueuedState(st);
        GXCommandProcessor::EvaluateTEV(st, ras, ras1, uIndT, vIndT, dMainU, dMainV, dMainUy, dMainVy, indOut);
        CHECK(std::memcmp(indOut, blendExpected, 4) == 0);

        // 13g. Affine and perspective mip textured triangle rendering.
        gx->ResetState();
        gx->SetTextureFilterEnabled(true);
        gx->HandleBPRegister(0x40, (1u << 0) | (7u << 1) | (1u << 4));
        gx->HandleBPRegister(0x41, (1u << 3) | (1u << 4));
        gx->HandleBPRegister(0xF3, (7u << 16) | (7u << 19));
        gx->HandleBPRegister(0x00, 1u | (1u << 4));
        gx->HandleBPRegister(0x28, (1u << 6) | (7u << 7));
        gx->HandleBPRegister(0xC0, (15u << 12) | (15u << 8) | (15u << 4) | 8u | (1u << 19));
        gx->HandleBPRegister(0xC1, (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4) | (1u << 19));
        gx->HandleBPRegister(0x80, 0u | (1u << 5)); // point mip
        gx->HandleBPRegister(0x84, 0x20u << 8);
        gx->HandleBPRegister(0x88, 3u | (3u << 10) | (6u << 20));
        gx->HandleBPRegister(0x94, 0x80004000u >> 5);
        auto ResetEfbForMip = [&]() {
            std::fill(gx->efbColor.begin(), gx->efbColor.end(), 0u);
            std::fill(gx->efbDepth24.begin(), gx->efbDepth24.end(), 0x00FFFFFFu);
            gx->stateDirty = true;
        };
        auto MakeVert = [](float x, float y, float iw, float u) {
            RasterVertex v{};
            v.sx = x; v.sy = y; v.sz = 100.0f; v.invW = iw;
            v.u[0] = u; v.v[0] = 0.125f;
            return v;
        };
        ResetEfbForMip();
        RasterVertex a0 = MakeVert(0, 0, 1.0f, 0.0f), a1 = MakeVert(4, 0, 1.0f, 3.0f);
        RasterVertex a2 = MakeVert(4, 4, 1.0f, 3.0f), a3 = MakeVert(0, 4, 1.0f, 0.0f);
        gx->QueueTriangle(a0, a1, a2);
        gx->QueueTriangle(a0, a2, a3);
        gx->FlushRasterBatch();
        CHECK(gx->efbColor[1 * GXCommandProcessor::EFB_MAX_W + 1] == Efb6(PackRGBA8(lvl2[0])));
        gx->HandleBPRegister(0x80, 0u | (2u << 5)); // linear mip
        ResetEfbForMip();
        gx->QueueTriangle(a0, a1, a2);
        gx->QueueTriangle(a0, a2, a3);
        gx->FlushRasterBatch();
        CHECK(gx->efbColor[1 * GXCommandProcessor::EFB_MAX_W + 1] == Efb6(PackRGBA8(blendExpected)));
        ResetEfbForMip();
        RasterVertex p0 = MakeVert(0, 0, 1.0f, 0.0f);
        RasterVertex p1 = MakeVert(4, 0, 1.0f, 2.8125f);
        RasterVertex p2 = MakeVert(4, 4, 0.5f, 2.8125f);
        RasterVertex p3 = MakeVert(0, 4, 0.5f, 0.0f);
        gx->QueueTriangle(p0, p1, p2);
        gx->QueueTriangle(p0, p2, p3);
        gx->FlushRasterBatch();
        CHECK(gx->efbColor[0 * GXCommandProcessor::EFB_MAX_W + 2] == Efb6(PackRGBA8(blendExpected)));
    }

    std::puts("ALL GX RUNTIME TESTS PASSED");
    return 0;
}
