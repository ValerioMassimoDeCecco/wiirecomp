// Test su device reale del backend GX DirectX 12: quad sintetico con texture ad
// alpha binario (metà opaca, metà trasparente) attraverso SubmitTriangles +
// ReadbackEfb. Verifica upload texture, sampler, TEV (color=ras, alpha=tex*ras)
// e blend SRC_ALPHA/INV_SRC_ALPHA sul render target EFB.
#include "../include/gx_d3d12_backend.hpp"

#include <array>
#include <cstdio>
#include <dxgi1_6.h>
#include <windows.h>

using namespace WiiPort;
using State = GXCommandProcessor::GxHwState;
using Tri = GXCommandProcessor::GxHwTri;

static int g_Fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_Fail; } else { std::printf("ok: %s\n", msg); } } while (0)

static ID3D12Device* MakeDevice() {
    ID3D12Device* dev = nullptr;
    if (SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev))) && dev) return dev;
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    IDXGIAdapter* warp = nullptr;
    if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) {
        D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev));
        warp->Release();
    }
    factory->Release();
    return dev;
}

int main() {
    ID3D12Device* dev = MakeDevice();
    if (!dev) { std::printf("SKIP: nessun device D3D12 disponibile\n"); return 77; }

    GxD3d12Backend backend;
    if (!backend.Initialize(dev, [](const char* m) { std::printf("%s\n", m); })) {
        std::printf("FAIL: Initialize backend\n");
        return 1;
    }
    CHECK(backend.IsReady(), "backend ready");

    // Texture 8x8: meta' sinistra opaca rossa, meta' destra trasparente verde.
    GXCommandProcessor::CachedTexture tex;
    tex.width = 8; tex.height = 8; tex.addr = 0x80000000;
    tex.rgba.resize(64);
    for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) {
        const bool opaque = x < 4;
        const uint32_t r = opaque ? 255 : 0, g = opaque ? 0 : 255, b = 0, a = opaque ? 255 : 0;
        tex.rgba[y * 8 + x] = r | (g << 8) | (b << 16) | (a << 24);
    }
    tex.sig0 = 0x11111111; tex.sigMid = 0x22222222; tex.sigEnd = 0x33333333;

    State st;
    st.activeTevStages = 1;
    st.tevStages[0].texEnable = true;
    st.tevStages[0].texMap = 0;
    st.tevStages[0].texCoord = 0;
    st.tevStages[0].rasChan = 0;
    st.tevStages[0].colorInA = 15; st.tevStages[0].colorInB = 15; st.tevStages[0].colorInC = 15; st.tevStages[0].colorInD = 10;
    st.tevStages[0].colorClamp = 1;
    st.tevStages[0].alphaInA = 7; st.tevStages[0].alphaInB = 4; st.tevStages[0].alphaInC = 5; st.tevStages[0].alphaInD = 7;
    st.tevStages[0].alphaClamp = 1;
    st.stageReadsTex[0] = true;
    st.stageReadsRas[0] = true;
    for (int i = 0; i < 4; ++i) { st.swapTable[i][0] = 0; st.swapTable[i][1] = 1; st.swapTable[i][2] = 2; st.swapTable[i][3] = 3; }
    st.stageTex[0] = &tex;
    st.textures[0].width = 8; st.textures[0].height = 8; st.textures[0].format = 6;
    st.blendEnable = true; st.srcFactor = 4; st.dstFactor = 5;
    st.zEnable = false; st.zFunc = 7; st.zUpdate = false;
    st.efbPixelFormat = 0; // RGB8: nessuna quantizzazione dell'uscita
    st.scissorX0 = 0; st.scissorY0 = 0; st.scissorX1 = 719; st.scissorY1 = 575;

    const uint32_t W = 720, H = 576;
    auto mkVert = [](float sx, float sy, float u, float v) {
        GXCommandProcessor::GxHwVertex vert;
        vert.sx = sx; vert.sy = sy; vert.sz = 0; vert.invW = 1.0f;
        vert.c0[0] = 255; vert.c0[1] = 128; vert.c0[2] = 64; vert.c0[3] = 255;
        vert.c1[0] = vert.c1[1] = vert.c1[2] = vert.c1[3] = 0;
        vert.u[0] = u; vert.v[0] = v;
        return vert;
    };
    Tri tris[2];
    tris[0].v[0] = mkVert(0, 0, 0, 0); tris[0].v[1] = mkVert(720, 0, 1, 0); tris[0].v[2] = mkVert(0, 576, 0, 1);
    tris[1].v[0] = mkVert(720, 0, 1, 0); tris[1].v[1] = mkVert(720, 576, 1, 1); tris[1].v[2] = mkVert(0, 576, 0, 1);
    tris[0].stateIdx = tris[1].stateIdx = 0;

    CHECK(backend.ClearEfb(0xFF000000u, 0x00FFFFFFu, W, H), "ClearEfb");
    CHECK(backend.SubmitTriangles(tris, 2, &st, 1, W, H), "SubmitTriangles quad");
    std::vector<uint32_t> color, depth;
    CHECK(backend.ReadbackEfb(color, depth, W, H), "ReadbackEfb");
    if (color.size() == (size_t)W * H) {
        auto px = [&](uint32_t x, uint32_t y) { return color[(size_t)y * W + x]; };
        const uint32_t left = px(100, 100), right = px(600, 100);
        std::printf("  px(100,100)=0x%08X (atteso ~0xFF4080FF ras)  px(600,100)=0x%08X (atteso ~0xFF000000 trasparente)\n", left, right);
        auto nearPx = [](uint32_t p, uint32_t r, uint32_t g, uint32_t b, int tol) {
            return std::abs((int)(p & 0xFFu) - (int)r) <= tol && std::abs((int)((p >> 8) & 0xFFu) - (int)g) <= tol &&
                   std::abs((int)((p >> 16) & 0xFFu) - (int)b) <= tol;
        };
        CHECK(nearPx(left, 255, 128, 64, 4), "texel opaco: colore ras scritto");
        // RGB preservato; l'alpha nel RT e' l'alpha sorgente (0) per costruzione del blend alpha.
        CHECK(nearPx(right, 0, 0, 0, 4), "texel trasparente: dst RGB preservato dal blend");
    } else {
        CHECK(false, "readback dimensioni");
    }

    // Caso 2 (draw bg del gioco): additivo, colore = tex * ras con ras scuro (22).
    {
        GXCommandProcessor::CachedTexture photo;
        photo.width = 8; photo.height = 8; photo.addr = 0x80001000;
        photo.rgba.assign(64, 41u | (121u << 8) | (148u << 16) | (255u << 24)); // (41,121,148,255)
        photo.sig0 = 0x44444444; photo.sigMid = 0x55555555; photo.sigEnd = 0x66666666;
        State pst;
        pst.activeTevStages = 1;
        pst.tevStages[0] = st.tevStages[0];
        pst.tevStages[0].colorInA = 15; pst.tevStages[0].colorInB = 8; pst.tevStages[0].colorInC = 10; pst.tevStages[0].colorInD = 15;
        pst.stageReadsTex[0] = true; pst.stageReadsRas[0] = true;
        for (int i = 0; i < 4; ++i) { pst.swapTable[i][0] = 0; pst.swapTable[i][1] = 1; pst.swapTable[i][2] = 2; pst.swapTable[i][3] = 3; }
        pst.stageTex[0] = &photo;
        pst.textures[0] = st.textures[0];
        pst.blendEnable = true; pst.srcFactor = 1; pst.dstFactor = 1;
        pst.zEnable = false; pst.zFunc = 7; pst.zUpdate = false;
        pst.efbPixelFormat = 0;
        pst.scissorX0 = 0; pst.scissorY0 = 0; pst.scissorX1 = 719; pst.scissorY1 = 575;
        Tri ptris[2];
        auto mkDark = [](float sx, float sy, float u, float v) {
            GXCommandProcessor::GxHwVertex vert;
            vert.sx = sx; vert.sy = sy; vert.sz = 0; vert.invW = 1.0f;
            vert.c0[0] = 22; vert.c0[1] = 22; vert.c0[2] = 22; vert.c0[3] = 255;
            vert.u[0] = u; vert.v[0] = v;
            return vert;
        };
        ptris[0].v[0] = mkDark(0, 0, 0, 0); ptris[0].v[1] = mkDark(720, 0, 1, 0); ptris[0].v[2] = mkDark(0, 576, 0, 1);
        ptris[1].v[0] = mkDark(720, 0, 1, 0); ptris[1].v[1] = mkDark(720, 576, 1, 1); ptris[1].v[2] = mkDark(0, 576, 0, 1);
        ptris[0].stateIdx = ptris[1].stateIdx = 0;
        CHECK(backend.ClearEfb(0xFF000000u, 0x00FFFFFFu, W, H), "ClearEfb caso2");
        CHECK(backend.SubmitTriangles(ptris, 2, &pst, 1, W, H), "SubmitTriangles bg additivo");
        CHECK(backend.ReadbackEfb(color, depth, W, H), "ReadbackEfb caso2");
        const uint32_t p = color[(size_t)100 * W + 100];
        std::printf("  caso2 px(100,100)=0x%08X (atteso ~tex*22/255=(4,10,13))\n", p);
        auto nearPx2 = [](uint32_t pp, uint32_t r, uint32_t g, uint32_t b, int tol) {
            return std::abs((int)(pp & 0xFFu) - (int)r) <= tol && std::abs((int)((pp >> 8) & 0xFFu) - (int)g) <= tol &&
                   std::abs((int)((pp >> 16) & 0xFFu) - (int)b) <= tol;
        };
        CHECK(nearPx2(p, 4, 10, 13, 3), "bg additivo: tex*ras scuro");
    }

    // Caso 3 (regressione slot descrittori per-segmento): due segmenti con texture
    // diverse nello stesso submit. Il primo segmento deve continuare a campionare
    // la SUA texture anche se il secondo ha copiato descrittori dopo.
    {
        GXCommandProcessor::CachedTexture texR, texB;
        texR.width = texB.width = 4; texR.height = texB.height = 4;
        texR.addr = 0x80002000; texB.addr = 0x80003000;
        texR.rgba.assign(16, 255u | (255u << 24));                    // rosso opaco
        texB.rgba.assign(16, 255u << 16 | (255u << 24));              // blu opaco
        texR.sig0 = texR.sigMid = texR.sigEnd = 0xAAAAAAAA;
        texB.sig0 = texB.sigMid = texB.sigEnd = 0xBBBBBBBB;
        auto mkState = [&](GXCommandProcessor::CachedTexture* t) {
            State s;
            s.activeTevStages = 1;
            s.tevStages[0].texEnable = true;
            s.tevStages[0].texMap = 0; s.tevStages[0].texCoord = 0; s.tevStages[0].rasChan = 0;
            s.tevStages[0].colorInA = 15; s.tevStages[0].colorInB = 8; s.tevStages[0].colorInC = 12; s.tevStages[0].colorInD = 15;
            s.tevStages[0].colorClamp = 1;
            s.tevStages[0].alphaInA = 7; s.tevStages[0].alphaInB = 7; s.tevStages[0].alphaInC = 7; s.tevStages[0].alphaInD = 7;
            s.tevStages[0].alphaClamp = 1;
            s.stageReadsTex[0] = true; s.stageReadsRas[0] = false;
            for (int i = 0; i < 4; ++i) { s.swapTable[i][0] = 0; s.swapTable[i][1] = 1; s.swapTable[i][2] = 2; s.swapTable[i][3] = 3; }
            s.stageTex[0] = t;
            s.textures[0].width = 4; s.textures[0].height = 4; s.textures[0].format = 6;
            s.blendEnable = false;
            s.zEnable = false; s.zFunc = 7; s.zUpdate = false;
            s.efbPixelFormat = 0;
            s.scissorX0 = 0; s.scissorY0 = 0; s.scissorX1 = 719; s.scissorY1 = 575;
            return s;
        };
        State segStates[2] = { mkState(&texR), mkState(&texB) };
        auto mkQ = [](float x0, float x1) {
            auto v = [](float sx, float sy, float u, float vv) {
                GXCommandProcessor::GxHwVertex vert;
                vert.sx = sx; vert.sy = sy; vert.sz = 0; vert.invW = 1.0f;
                vert.c0[0] = vert.c0[1] = vert.c0[2] = vert.c0[3] = 255;
                vert.u[0] = u; vert.v[0] = vv;
                return vert;
            };
            std::array<Tri, 2> t;
            t[0].v[0] = v(x0, 0, 0, 0); t[0].v[1] = v(x1, 0, 1, 0); t[0].v[2] = v(x0, 576, 0, 1);
            t[1].v[0] = v(x1, 0, 1, 0); t[1].v[1] = v(x1, 576, 1, 1); t[1].v[2] = v(x0, 576, 0, 1);
            return t;
        };
        Tri segTris[4];
        auto qL = mkQ(0, 360), qR = mkQ(360, 720);
        segTris[0] = qL[0]; segTris[1] = qL[1]; segTris[2] = qR[0]; segTris[3] = qR[1];
        segTris[0].stateIdx = segTris[1].stateIdx = 0;
        segTris[2].stateIdx = segTris[3].stateIdx = 1;
        CHECK(backend.ClearEfb(0xFF000000u, 0x00FFFFFFu, W, H), "ClearEfb caso3");
        CHECK(backend.SubmitTriangles(segTris, 4, segStates, 2, W, H), "SubmitTriangles due segmenti");
        CHECK(backend.ReadbackEfb(color, depth, W, H), "ReadbackEfb caso3");
        const uint32_t pl = color[(size_t)100 * W + 100];
        const uint32_t pr = color[(size_t)100 * W + 500];
        std::printf("  caso3 pxL=0x%08X (atteso rosso) pxR=0x%08X (atteso blu)\n", pl, pr);
        auto nearPx3 = [](uint32_t pp, uint32_t r, uint32_t g, uint32_t b, int tol) {
            return std::abs((int)(pp & 0xFFu) - (int)r) <= tol && std::abs((int)((pp >> 8) & 0xFFu) - (int)g) <= tol &&
                   std::abs((int)((pp >> 16) & 0xFFu) - (int)b) <= tol;
        };
        CHECK(nearPx3(pl, 255, 0, 0, 4), "segmento 0 campiona la SUA texture (rossa)");
        CHECK(nearPx3(pr, 0, 0, 255, 4), "segmento 1 campiona la SUA texture (blu)");
    }

    dev->Release();
    if (g_Fail) { std::printf("test_gx_d3d12_gpu: %d FAIL\n", g_Fail); return 1; }
    std::printf("test_gx_d3d12_gpu: tutti i check superati\n");
    return 0;
}
