// Regression test della fedeltà visiva GX: dithering EFB (RGBA6) e filtro texture bilineare.
// Verifica la matematica contro i valori documentati dell'hardware Flipper/Hollywood
// (Bayer 2x2 su CMODE0.dither; campionamento a centri texel con spostamento di mezzo texel).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

} // namespace

int main() {
    TestEfbDitherPattern();
    TestEfbDitherChannelsAndQuantisation();
    TestBilinearExactTexels();
    TestBilinearMidpoints();
    TestBilinearWrapModes();
    TestBilinearAllWeights();
    std::printf("ALL GX VISUAL TESTS PASSED\n");
    return 0;
}
