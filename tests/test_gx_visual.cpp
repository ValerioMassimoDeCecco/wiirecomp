// Regression test della fedeltà visiva GX: dithering EFB (RGBA6) e filtro texture bilineare.
// Verifica la matematica contro i valori documentati dell'hardware Flipper/Hollywood
// (Bayer 2x2 su CMODE0.dither; campionamento a centri texel con spostamento di mezzo texel).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

#include "gx_fifo.hpp"

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

namespace {

// Pack helper: R in the low byte, as efbColor and texture data expect.
uint32_t Pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a = 0xFF) {
    return (a << 24) | (b << 16) | (g << 8) | r;
}
uint32_t R(uint32_t px) { return px & 0xFFu; }
uint32_t G(uint32_t px) { return (px >> 8) & 0xFFu; }
uint32_t B(uint32_t px) { return (px >> 16) & 0xFFu; }
uint32_t A(uint32_t px) { return (px >> 24) & 0xFFu; }

void TestEfbFormats() {
    const uint32_t px = Pack(125, 70, 201, 131);
    CHECK(GXCommandProcessor::QuantizeEfbColor(px, 0, true, 0, 0) == Pack(125, 70, 201));
    CHECK(GXCommandProcessor::QuantizeEfbColor(px, 1, false, 0, 0) == Pack(125, 69, 203, 130));
    CHECK(GXCommandProcessor::QuantizeEfbColor(px, 2, true, 0, 0) == Pack(123, 69, 206));
    CHECK(A(GXCommandProcessor::QuantizeEfbColor(px, 1, true, 1, 0)) == 130);
    CHECK(GXCommandProcessor::QuantizeEfbColor(px, 7, true, 0, 0) == px);
    for (uint32_t v = 0; v < 256; ++v) {
        const uint32_t gray = Pack(v, v, v, v);
        const uint32_t six = (v & 0xFCu) | (v >> 6);
        const uint32_t five = (v & 0xF8u) | (v >> 5);
        CHECK(GXCommandProcessor::QuantizeEfbColor(gray, 1, false, 0, 0) == Pack(six, six, six, six));
        CHECK(GXCommandProcessor::QuantizeEfbColor(gray, 2, false, 0, 0) == Pack(five, six, five));
    }
}

void AppendWord(std::vector<uint8_t>& bytes, uint32_t word) {
    for (int shift = 24; shift >= 0; shift -= 8) bytes.push_back((uint8_t)(word >> shift));
}

void SendRegister(GXCommandProcessor& gx, uint8_t command, uint8_t reg, uint32_t value) {
    std::vector<uint8_t> bytes = {command, reg};
    AppendWord(bytes, value);
    if (command == 0x61) bytes.erase(bytes.begin() + 2);
    gx.PushData(bytes.data(), bytes.size());
}

void DrawTriangle(GXCommandProcessor& gx, float x, float y, uint32_t color) {
    std::vector<uint8_t> bytes = {0x90, 0, 3};
    const float positions[3][3] = {{x, y, 0}, {x + 8, y, 0}, {x, y + 8, 0}};
    for (const auto& pos : positions) {
        for (float f : pos) {
            uint32_t bits;
            std::memcpy(&bits, &f, sizeof(bits));
            AppendWord(bytes, bits);
        }
        for (int shift = 0; shift < 32; shift += 8) bytes.push_back((uint8_t)(color >> shift));
    }
    gx.PushData(bytes.data(), bytes.size());
}

void TestEfbWrites() {
    GXCommandProcessor gx;
    SendRegister(gx, 0x08, 0x50, (1u << 9) | (1u << 13)); // direct position and color
    SendRegister(gx, 0x08, 0x70, 1u | (4u << 1) | (5u << 14)); // XYZ floats, RGBA8
    SendRegister(gx, 0x61, 0x40, 0); // no depth test
    SendRegister(gx, 0x61, 0x41, 0x18); // color and alpha
    const uint32_t px = Pack(125, 70, 201, 131);
    SendRegister(gx, 0x61, 0x43, 1);
    DrawTriangle(gx, 4, 4, px);
    SendRegister(gx, 0x61, 0x43, 2);
    DrawTriangle(gx, 16, 4, px);
    SendRegister(gx, 0x61, 0x43, 0);
    DrawTriangle(gx, 28, 4, px);
    SendRegister(gx, 0x61, 0x45, 0); // flush queued triangles
    CHECK(gx.efbColor[5 * gx.efbW + 5] == Pack(125, 69, 203, 130));
    CHECK(gx.efbColor[5 * gx.efbW + 17] == Pack(123, 69, 206));
    CHECK(gx.efbColor[5 * gx.efbW + 29] == Pack(125, 70, 201));

    SendRegister(gx, 0x61, 0x43, 1);
    SendRegister(gx, 0x61, 0x40, 0x1F); // always pass and update depth
    SendRegister(gx, 0x61, 0x41, 0x10); // alpha only
    DrawTriangle(gx, 4, 4, Pack(1, 2, 3, 87));
    SendRegister(gx, 0x61, 0x45, 0);
    CHECK(gx.efbColor[5 * gx.efbW + 5] == Pack(125, 69, 203, 85));

    SendRegister(gx, 0x61, 0x40, 0);
    SendRegister(gx, 0x61, 0x41, 0x1C); // color, alpha and dither
    DrawTriangle(gx, 40, 4, px);
    SendRegister(gx, 0x61, 0x45, 0);
    for (int y = 5; y < 7; ++y)
        for (int x = 41; x < 43; ++x)
            CHECK(gx.efbColor[(size_t)y * gx.efbW + x] ==
                  GXCommandProcessor::QuantizeEfbColor(px, 1, true, x, y));

    SendRegister(gx, 0x61, 0x41, 0x18);
    DrawTriangle(gx, 52, 4, Pack(0, 0, 0));
    DrawTriangle(gx, 64, 4, Pack(0, 0, 0));
    SendRegister(gx, 0x61, 0x41, 0x18 | 1 | (5u << 5) | (4u << 8));
    DrawTriangle(gx, 52, 4, Pack(255, 128, 64, 128)); // fast blend
    SendRegister(gx, 0x61, 0x41, 0x08 | 1 | (5u << 5) | (4u << 8));
    DrawTriangle(gx, 64, 4, Pack(255, 128, 64, 128)); // generic blend, preserve alpha
    SendRegister(gx, 0x61, 0x45, 0);
    CHECK(gx.efbColor[5 * gx.efbW + 53] == Pack(130, 65, 32, 130));
    CHECK(gx.efbColor[5 * gx.efbW + 65] == Pack(130, 65, 32, 255));

    SendRegister(gx, 0x61, 0x43, 2);
    SendRegister(gx, 0x61, 0x40, 0x1F);
    SendRegister(gx, 0x61, 0x41, 0x10); // no alpha storage in RGB565
    DrawTriangle(gx, 64, 4, Pack(0, 0, 0, 0));
    SendRegister(gx, 0x61, 0x45, 0);
    CHECK(gx.efbColor[5 * gx.efbW + 65] == Pack(130, 65, 32, 255));

    std::vector<uint8_t> memory(128);
    memory[32] = 131; memory[33] = 125; // AR and GB planes of a one-texel RGBA8 tile
    memory[64] = 70; memory[65] = 201;
    gx.BindMemory(memory.data(), memory.size(), nullptr, 0, {});
    SendRegister(gx, 0x61, 0x94, 1);
    SendRegister(gx, 0x61, 0x88, 6u << 20);
    SendRegister(gx, 0x61, 0x28, 1u << 6);
    SendRegister(gx, 0x61, 0xC0, (1u << 19) | (15u << 12) | (15u << 8) | (15u << 4) | 8u);
    SendRegister(gx, 0x61, 0xC1, (1u << 19) | (7u << 13) | (7u << 10) | (7u << 7) | (4u << 4));
    SendRegister(gx, 0x61, 0x40, 0);
    SendRegister(gx, 0x61, 0x41, 0x18);
    SendRegister(gx, 0x61, 0x43, 1);
    DrawTriangle(gx, 76, 4, Pack(255, 255, 255));
    SendRegister(gx, 0x61, 0x45, 0);
    CHECK(gx.efbColor[5 * gx.efbW + 77] == Pack(125, 69, 203, 130));

    SendRegister(gx, 0x61, 0x4F, (131u << 8) | 125u);
    SendRegister(gx, 0x61, 0x50, (70u << 8) | 201u);
    SendRegister(gx, 0x61, 0x52, 1u << 11); // copy clear
    CHECK(gx.efbColor[5 * gx.efbW + 77] == Pack(125, 69, 203, 130));
}

void TestEfbCopyFilter() {
    GXCommandProcessor gx;
    std::vector<uint8_t> memory(1024);
    gx.BindMemory(memory.data(), memory.size(), nullptr, 0, {});
    const uint32_t rows[] = {20, 40, 80, 120, 160};
    for (uint32_t y = 9; y <= 13; ++y) {
        const uint32_t v = rows[y - 9];
        gx.efbColor[y * gx.efbW + 3] = gx.efbColor[y * gx.efbW + 4] = Pack(v, v, v);
    }
    SendRegister(gx, 0x61, 0x49, 3u | (10u << 10));
    SendRegister(gx, 0x61, 0x4A, 1u | (2u << 10)); // 2 x 3 source
    SendRegister(gx, 0x61, 0x4B, 1); // destination at byte 32
    SendRegister(gx, 0x61, 0x4D, 1); // 32-byte stride
    auto CheckRow = [&](int row, int gray) {
        const uint8_t y = (uint8_t)(16 + ((220 * gray + 128) >> 8));
        const size_t offset = 32 + row * 32;
        CHECK(memory[offset] == y && memory[offset + 1] == 128);
        CHECK(memory[offset + 2] == y && memory[offset + 3] == 128);
    };
    SendRegister(gx, 0x61, 0x52, 1u << 14); // default filter is identity
    CheckRow(0, 40); CheckRow(1, 80); CheckRow(2, 120);

    SendRegister(gx, 0x61, 0x53, 32); // 32 above, 32 below
    SendRegister(gx, 0x61, 0x54, 32u << 6);
    SendRegister(gx, 0x61, 0x52, 1u << 14);
    CheckRow(0, 50); CheckRow(1, 80); CheckRow(2, 120);
    SendRegister(gx, 0x61, 0x52, (1u << 14) | 3u); // clamp to source rectangle
    CheckRow(0, 60); CheckRow(1, 80); CheckRow(2, 100);

    SendRegister(gx, 0x61, 0x53, 16u | (16u << 6) | (32u << 12));
    SendRegister(gx, 0x61, 0x54, 0);
    SendRegister(gx, 0x61, 0x52, 1u << 14);
    CheckRow(0, 30); CheckRow(1, 60); CheckRow(2, 100);

    for (uint32_t y = 9; y <= 13; ++y)
        gx.efbColor[y * gx.efbW + 3] = gx.efbColor[y * gx.efbW + 4] = Pack(255, 255, 255);
    SendRegister(gx, 0x61, 0x53, 0xFFFFFF);
    SendRegister(gx, 0x61, 0x54, 0xFFFFFF);
    SendRegister(gx, 0x61, 0x52, 1u << 14);
    CheckRow(1, 221); // 9-bit accumulator wraps before saturation
    gx.ResetState();
    CHECK(gx.copyFilterLo == 0x595000 && gx.copyFilterHi == 0x15);

    gx.SetInternalScale(2);
    for (uint32_t y : {9u, 11u}) for (uint32_t x = 3; x <= 4; ++x) {
        const uint32_t color = y == 9 ? (x == 3 ? Pack(255, 0, 0) : Pack(0, 255, 0))
                                      : (x == 3 ? Pack(0, 0, 255) : Pack(255, 255, 255));
        for (uint32_t dy = 0; dy < 2; ++dy) for (uint32_t dx = 0; dx < 2; ++dx)
            gx.efbColor[(y * 2 + dy) * gx.efbW + x * 2 + dx] = color;
    }
    SendRegister(gx, 0x61, 0x53, 16);
    SendRegister(gx, 0x61, 0x54, 48u << 6);
    SendRegister(gx, 0x61, 0x52, 1u << 14);
    CHECK(memory[32] == 51 && memory[33] == 156 && memory[34] == 212 && memory[35] == 124);
}

// Flipper dithers into the 6-bit EFB with a 2x2 Bayer matrix:
//   v' = (v - (v >> 6)) + ((x ^ y) << 1) + y, then quantised to 6 bits and expanded to 8.
void TestEfbDitherPattern() {
    const uint32_t gray = Pack(128, 128, 128);   // 126..129 before quantisation
    CHECK(R(GXCommandProcessor::ApplyEfbDither(gray, 0, 0)) == 125); // 126 >> 2 = 31
    CHECK(R(GXCommandProcessor::ApplyEfbDither(gray, 1, 0)) == 130); // 128 >> 2 = 32
    CHECK(R(GXCommandProcessor::ApplyEfbDither(gray, 0, 1)) == 130); // 129 >> 2 = 32
    CHECK(R(GXCommandProcessor::ApplyEfbDither(gray, 1, 1)) == 125); // 127 >> 2 = 31

    // The matrix is 2x2: it repeats with the pixel parity on both axes.
    CHECK(GXCommandProcessor::ApplyEfbDither(gray, 5, 7) == GXCommandProcessor::ApplyEfbDither(gray, 1, 1));
    CHECK(R(GXCommandProcessor::ApplyEfbDither(gray, 6, 7)) == R(GXCommandProcessor::ApplyEfbDither(gray, 0, 1)));
}

void TestEfbDitherChannelsAndQuantisation() {
    // Channels are dithered independently; alpha is never touched.
    const uint32_t px = Pack(0, 200, 255, 0x40);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            const uint32_t d = GXCommandProcessor::ApplyEfbDither(px, x, y);
            CHECK(A(d) == 0x40);
            CHECK(R(d) == 0);                    // 0..3 quantise back to 0
            CHECK(G(d) >= 199u && G(d) <= 203u);  // 197..200 -> 6 bit -> expand
            CHECK(B(d) == 255u);                 // 252..255 -> 63 -> 255
        }
    }

    // White stays white: the bias is absorbed by the quantisation.
    const uint32_t white = Pack(255, 255, 255);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x)
            CHECK(R(GXCommandProcessor::ApplyEfbDither(white, x, y)) == 255u);

    // The dither pattern is two 8-bit levels two apart: that is the banding removal.
    const uint32_t mid = Pack(64, 64, 64);
    const uint32_t lo = R(GXCommandProcessor::ApplyEfbDither(mid, 0, 0));
    const uint32_t hi = R(GXCommandProcessor::ApplyEfbDither(mid, 1, 0));
    CHECK(lo == 60u);  // 63 >> 2 = 15
    CHECK(hi == 65u);  // 65 >> 2 = 16
}

// Bilinear fetch in 16.16 texel coordinates: fp = texel_index * 65536.
int64_t Fp(float texels) { return (int64_t)(texels * 65536.0f + 0.5f); }

void TestBilinearExactTexels() {
    // 2x2 texture with a known ramp on red.
    std::vector<uint32_t> tex = {
        Pack(0, 0, 0), Pack(85, 0, 0),
        Pack(170, 0, 0), Pack(255, 0, 0),
    };
    const uint32_t* data = tex.data();
    // Sampling at a texel centre returns that texel unchanged (half-texel shift).
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(0.5f), Fp(0.5f))) == 0);
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(1.5f), Fp(0.5f))) == 85);
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(0.5f), Fp(1.5f))) == 170);
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(1.5f), Fp(1.5f))) == 255);
    CHECK(A(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(0.5f), Fp(0.5f))) == 255);
}

void TestBilinearMidpoints() {
    std::vector<uint32_t> tex = {
        Pack(0, 0, 0), Pack(100, 0, 0),
        Pack(100, 0, 0), Pack(0, 0, 0),
    };
    const uint32_t* data = tex.data();
    // Exactly between two texels (0 and 100) -> 50.
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(1.0f), Fp(0.5f))) == 50);
    // Centre of the 2x2 block: average of 0, 100, 100, 0.
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(1.0f), Fp(1.0f))) == 50);
    // A quarter of the way from texel 0 towards texel 1.
    const uint32_t quarter = GXCommandProcessor::SampleBilinearFp(data, 2, 2, 0, 0, Fp(0.75f), Fp(0.5f));
    CHECK(R(quarter) >= 24u && R(quarter) <= 26u);
}

void TestBilinearWrapModes() {
    // Horizontal ramp 0, 255 so the wrap mode changes the result.
    std::vector<uint32_t> tex = { Pack(0, 0, 0), Pack(255, 0, 0) };
    const uint32_t* data = tex.data();

    // Clamp: outside the left edge both taps are the first texel.
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 1, 0, 0, Fp(0.25f), Fp(0.5f))) == 0);
    // Clamp at the right texel centre: pure last texel, no blend with a wrapped 0.
    CHECK(R(GXCommandProcessor::SampleBilinearFp(data, 2, 1, 0, 0, Fp(1.5f), Fp(0.5f))) == 255);

    // Repeat: the neighbour of the last texel is texel 0, so the seam blends.
    const uint32_t seam = GXCommandProcessor::SampleBilinearFp(data, 2, 1, 1, 0, Fp(1.75f), Fp(0.5f));
    CHECK(R(seam) >= 189u && R(seam) <= 193u); // 255 * 0.75 = 191.25
}

void TestBilinearAllWeights() {
    const uint32_t tex[] = {Pack(0, 255, 17), Pack(255, 0, 230),
                            Pack(31, 127, 255), Pack(254, 128, 0)};
    for (int fy = 0; fy < 256; ++fy) {
        for (int fx = 0; fx < 256; ++fx) {
            const int weights[] = {(256 - fx) * (256 - fy), fx * (256 - fy),
                                   (256 - fx) * fy, fx * fy};
            uint32_t expected = 0xFF000000u;
            for (int shift = 0; shift < 24; shift += 8) {
                int value = 32768;
                for (int i = 0; i < 4; ++i) value += (int)((tex[i] >> shift) & 255u) * weights[i];
                expected |= (uint32_t)(value >> 16) << shift;
            }
            CHECK(GXCommandProcessor::SampleBilinearFp(tex, 2, 2, 0, 0,
                  32768 + (fx << 8), 32768 + (fy << 8)) == expected);
        }
    }
}

void TestMipFixedPointHelpers() {
    using GX = GXCommandProcessor;
    CHECK(GX::FixedLog2S28_4(1.0f) == 0);
    CHECK(GX::FixedLog2S28_4(2.0f) == 16);
    CHECK(GX::FixedLog2S28_4(4.0f) == 32);
    CHECK(GX::FixedLog2S28_4(0.5f) == -16);
    CHECK(GX::FixedLog2S28_4(0.0f) == -2032);
    CHECK(GX::FixedLog2S28_4(-1.0f) == -2032);
    CHECK(GX::FixedLog2S28_4(std::numeric_limits<float>::quiet_NaN()) == -2032);
    CHECK(GX::FixedLog2S28_4(std::numeric_limits<float>::infinity()) == -2032);

    CHECK(GX::NormToS17_7(0.125f, 4) == 64);
    CHECK(GX::NormToS17_7(0.1f, 4) == 51);
    CHECK(GX::NormToS17_7(-0.1f, 4) == -51);
    CHECK(GX::NormToS17_7(0.00001f, 4) == 0);
    CHECK(GX::NormToS17_7(std::numeric_limits<float>::quiet_NaN(), 4) == 0);
    CHECK(GX::NormToS17_7(1.0e9f, 4) == 268435456);
    CHECK(GX::NormToS17_7(-1.0e9f, 4) == -268435456);

    CHECK(GX::NormTo16_16(0.125f, 4) == 32768);
    CHECK(GX::NormTo16_16(0.00001f, 4) == 3);
    CHECK(GX::NormTo16_16(std::numeric_limits<float>::quiet_NaN(), 4) == 0);
    CHECK(GX::NormTo16_16(1.0e9f, 4) == 100000000000000LL);
    CHECK(GX::NormTo16_16(-1.0e9f, 4) == -100000000000000LL);

    CHECK(GX::WrapCoordHw(-5, 1, 1) == 0);
    CHECK(GX::WrapCoordHw(3, 0, 0) == 0);
    CHECK(GX::WrapCoordHw(-1, 4, 0) == 0);
    CHECK(GX::WrapCoordHw(4, 4, 0) == 3);
    CHECK(GX::WrapCoordHw(-1, 4, 1) == 3);
    CHECK(GX::WrapCoordHw(4, 4, 1) == 0);
    CHECK(GX::WrapCoordHw(2, 4, 1) == 2);
    CHECK(GX::WrapCoordHw(0, 4, 2) == 0);
    CHECK(GX::WrapCoordHw(1, 4, 2) == 1);
    CHECK(GX::WrapCoordHw(2, 4, 2) == 2);
    CHECK(GX::WrapCoordHw(3, 4, 2) == 3);
    CHECK(GX::WrapCoordHw(4, 4, 2) == 3);
    CHECK(GX::WrapCoordHw(5, 4, 2) == 2);
    CHECK(GX::WrapCoordHw(6, 4, 2) == 1);
    CHECK(GX::WrapCoordHw(7, 4, 2) == 0);
    CHECK(GX::WrapCoordHw(-1, 4, 2) == 0);
    CHECK(GX::WrapCoordHw(-2, 4, 2) == 1);
    CHECK(GX::WrapCoordHw(-1, 4, 3) == 0);
    CHECK(GX::WrapCoordHw(10, 4, 3) == 3);
    CHECK(GX::WrapCoordHw(5, 3, 1) == 0); // power-of-two mask even for NPOT logical size

    GXTextureState tx{};
    tx.maxLod = 0x100;
    tx.minLod = 0;
    int32_t lod = 0;
    bool linear = false;
    // Edge uses max(|du/dx|, |du/dy|); diagonal sums both.
    GX::CalculateLod(tx, 4, 4, 0.25f, 0.25f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0 && !linear);
    tx.diagLod = true;
    GX::CalculateLod(tx, 4, 4, 0.25f, 0.25f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 16 && !linear);
    tx.diagLod = false;

    // The linear flag is chosen from the pre-clamp LOD, but the clamp is unconditional.
    tx.minFilter = 1; tx.magFilter = 0;
    tx.minLod = 0x20;
    GX::CalculateLod(tx, 4, 4, 0.25f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0x20 && !linear);
    tx.minFilter = 0; tx.magFilter = 1;
    tx.minLod = 0;
    GX::CalculateLod(tx, 4, 4, 0.25f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0 && linear);
    tx.minFilter = 1; tx.magFilter = 0;
    GX::CalculateLod(tx, 4, 4, 0.5f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 16 && linear);

    // LOD bias is signed s2.5, shifted right once into s28.4.
    tx.minFilter = 0; tx.magFilter = 0;
    tx.lodBias = 0;
    GX::CalculateLod(tx, 4, 4, 0.5f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 16);
    tx.lodBias = 2;
    GX::CalculateLod(tx, 4, 4, 0.5f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 17);
    tx.lodBias = -2;
    GX::CalculateLod(tx, 4, 4, 0.5f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 15);
    tx.lodBias = 0;

    // Max is applied before min when min_lod > max_lod; lod_clamp is ignored.
    tx.maxLod = 0x10;
    GX::CalculateLod(tx, 4, 4, 0.75f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0x10);
    tx.minLod = 0x30;
    tx.maxLod = 0x20;
    tx.lodClamp = false;
    GX::CalculateLod(tx, 4, 4, 0.75f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0x30);
    tx.lodClamp = true;
    GX::CalculateLod(tx, 4, 4, 0.75f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0x30);

    // Zero and non-finite derivatives fall back to min_lod.
    tx.lodClamp = false;
    tx.minLod = 0x10;
    tx.maxLod = 0x100;
    GX::CalculateLod(tx, 4, 4, 0.0f, 0.0f, 0.0f, 0.0f, lod, linear);
    CHECK(lod == 0x10);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    GX::CalculateLod(tx, 4, 4, nan, nan, nan, nan, lod, linear);
    CHECK(lod == 0x10);
}

void TestSampleMipLevelFp() {
    using GX = GXCommandProcessor;
    GX::CachedTexture tex{};
    tex.width = 2; tex.height = 2;
    tex.rgba = {Pack(10, 0, 0), Pack(20, 0, 0), Pack(30, 0, 0), Pack(40, 0, 0)};
    GX::CachedMipLevel mip1{};
    mip1.width = 1; mip1.height = 1;
    mip1.rgba = {Pack(100, 0, 0)};
    tex.mips.push_back(mip1);

    CHECK(GX::SampleMipLevelFp(tex, 0, 0, 0, false, 0, 0) == Pack(10, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 128, 0, false, 0, 0) == Pack(20, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 0, 128, false, 0, 0) == Pack(30, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 128, 128, false, 0, 0) == Pack(40, 0, 0));
    // Levels are clamped and coordinates are shifted by the effective level.
    CHECK(GX::SampleMipLevelFp(tex, 5, 0, 0, false, 0, 0) == Pack(100, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, -3, 128, 0, false, 0, 0) == Pack(20, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 5, 1000, 1000, false, 0, 0) == Pack(100, 0, 0));

    // Hardware wrap rules on level 0 (dimension 2).
    CHECK(GX::SampleMipLevelFp(tex, 0, 256, 0, false, 0, 0) == Pack(20, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 256, 0, false, 1, 0) == Pack(10, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 256, 0, false, 2, 0) == Pack(20, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 384, 0, false, 2, 0) == Pack(10, 0, 0));
    CHECK(GX::SampleMipLevelFp(tex, 0, 256, 0, false, 3, 0) == Pack(20, 0, 0));

    // Linear path uses S17.7 half-texel subtraction and truncating >>14 averaging.
    GX::CachedTexture ramp{};
    ramp.width = 2; ramp.height = 2;
    ramp.rgba = {Pack(0, 0, 0), Pack(101, 0, 0), Pack(0, 0, 0), Pack(101, 0, 0)};
    CHECK(GX::SampleMipLevelFp(ramp, 0, 128, 64, true, 0, 0) == Pack(50, 0, 0));

    GX::CachedTexture empty{};
    CHECK(GX::SampleMipLevelFp(empty, 0, 0, 0, false, 0, 0) == 0xFFFFFFFFu);
}

void TestSampleMipFp() {
    using GX = GXCommandProcessor;
    GX::CachedTexture tex{};
    tex.width = 2; tex.height = 2;
    tex.rgba.assign(4, Pack(7, 8, 9, 10));
    GX::CachedMipLevel m1{}, m2{};
    m1.width = m1.height = 1; m1.rgba = {Pack(100, 0, 0, 255)};
    m2.width = m2.height = 1; m2.rgba = {Pack(50, 60, 70, 80)};
    tex.mips = {m1, m2};
    GXTextureState tx{};

    tx.mipmapFilter = 2; // linear mip filter
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 24, false) == Pack(75, 30, 35, 167));
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 16, false) == Pack(100, 0, 0, 255));
    tx.mipmapFilter = 1; // point mip filter
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 24, false) == Pack(50, 60, 70, 80));
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 23, false) == Pack(100, 0, 0, 255));
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 16, false) == Pack(100, 0, 0, 255));
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 31, false) == Pack(50, 60, 70, 80));
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, 0, false) == Pack(7, 8, 9, 10));
    CHECK(GX::SampleMipFp(tex, tx, 0, 0, -5, false) == Pack(7, 8, 9, 10));
}

void TestSampleTextureDeriv() {
    using GX = GXCommandProcessor;
    GX::CachedTexture tex{};
    tex.width = 2; tex.height = 2;
    tex.rgba = {Pack(0, 0, 0), Pack(200, 0, 0), Pack(0, 0, 0), Pack(200, 0, 0)};
    GX::CachedMipLevel m1{};
    m1.width = m1.height = 1; m1.rgba = {Pack(100, 0, 0)};
    tex.mips = {m1};
    GXTextureState tx{};
    tx.magFilter = tx.minFilter = 1;
    tx.mipmapFilter = 2;
    tx.minLod = 0; tx.maxLod = 0x100;

    // WII_TEX_FILTER=nearest / filtering disabled keeps legacy point-sampled level 0.
    CHECK(GX::SampleTextureDeriv(tex, tx, false, 0.75f, 0.25f, 0.75f, 0.0f, 0.0f, 0.0f) == Pack(200, 0, 0));

    // Mipmap None + linear filters uses the legacy 16.16 bilinear level-0 path.
    tx.mipmapFilter = 0;
    const uint32_t bil = GX::SampleTextureDeriv(tex, tx, true, 0.5f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f);
    const uint32_t refBil = GX::SampleBilinearFp(tex.rgba.data(), 2, 2, tx.wrapS, tx.wrapT,
                                                 GX::NormTo16_16(0.5f, 2), GX::NormTo16_16(0.25f, 2));
    CHECK(bil == refBil);
    CHECK(bil == Pack(100, 0, 0));
    // Mipmap None + nearest filters stays point-sampled.
    tx.magFilter = tx.minFilter = 0;
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.75f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f) == Pack(200, 0, 0));

    // duDx = 0.75 on a 2-texel-wide texture gives LOD 8 (0.5): point picks mip 1,
    // linear mip filter blends level 0 and mip 1 50/50.
    tx.magFilter = tx.minFilter = 1;
    tx.mipmapFilter = 1;
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.25f, 0.25f, 0.75f, 0.0f, 0.0f, 0.0f) == Pack(100, 0, 0));
    tx.mipmapFilter = 2;
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.25f, 0.25f, 0.75f, 0.0f, 0.0f, 0.0f) == Pack(50, 0, 0));

    // Bias and LOD clamps move the selected level.
    tx.mipmapFilter = 1;
    tx.magFilter = tx.minFilter = 0;
    tx.minLod = 0; tx.maxLod = 0x100;
    tx.lodBias = 0;
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.75f, 0.25f, 0.5f, 0.0f, 0.0f, 0.0f) == Pack(200, 0, 0));
    tx.lodBias = 16; // s2.5 +1.0 -> +8 in s28.4
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.75f, 0.25f, 0.5f, 0.0f, 0.0f, 0.0f) == Pack(100, 0, 0));
    tx.lodBias = -32; // s2.5 -2.0 -> -16 in s28.4
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.75f, 0.25f, 1.0f, 0.0f, 0.0f, 0.0f) == Pack(200, 0, 0));
    tx.lodBias = 0;
    tx.minLod = 0x10; tx.maxLod = 0x100;
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.75f, 0.25f, 0.5f, 0.0f, 0.0f, 0.0f) == Pack(100, 0, 0));
    tx.minLod = 0; tx.maxLod = 0;
    CHECK(GX::SampleTextureDeriv(tex, tx, true, 0.75f, 0.25f, 1.0f, 0.0f, 0.0f, 0.0f) == Pack(200, 0, 0));
}

} // namespace

int main() {
    TestEfbFormats();
    TestEfbWrites();
    TestEfbCopyFilter();
    TestEfbDitherPattern();
    TestEfbDitherChannelsAndQuantisation();
    TestBilinearExactTexels();
    TestBilinearMidpoints();
    TestBilinearWrapModes();
    TestBilinearAllWeights();
    TestMipFixedPointHelpers();
    TestSampleMipLevelFp();
    TestSampleMipFp();
    TestSampleTextureDeriv();
    std::printf("ALL GX VISUAL TESTS PASSED\n");
    return 0;
}
