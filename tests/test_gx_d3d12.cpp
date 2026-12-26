// Backend GX DirectX 12: mapping blend/z/sampler, codegen HLSL TEV (compilazione
// reale con D3DCompile, senza device) e chiave PSO. L'esecuzione su GPU vera richiede
// un device D3D12: e' coperta dalla smoke-run di Game_Native (log [GX-D3D12]).
#include "../include/gx_d3d12_backend.hpp"
#include "../include/config_manager.hpp"

#include <d3dcompiler.h>
#include <windows.h>
#include <cstdio>
#include <string>

using namespace WiiPort;
using State = GXCommandProcessor::GxHwState;

static int g_Fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_Fail; } else { std::printf("ok: %s\n", msg); } } while (0)

static bool Compiles(const std::string& code, const char* entry, const char* profile) {
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(code.c_str(), code.size(), nullptr, nullptr, nullptr, entry, profile, 0, 0, &blob, &err);
    if (FAILED(hr)) {
        std::printf("  D3DCompile %s/%s fallita: %s\n", entry, profile, err ? (const char*)err->GetBufferPointer() : "?");
        // Stampa le righe del sorgente attorno alla prima posizione d'errore (diagnostica).
        const std::string msg = err ? (const char*)err->GetBufferPointer() : "";
        const size_t p = msg.find('(');
        if (p != std::string::npos) {
            const int lineNo = std::atoi(msg.c_str() + p + 1) - 1;
            int cur = 0;
            size_t start = 0;
            for (size_t i = 0; i <= code.size() && cur <= lineNo + 2; ++i) {
                if (i == code.size() || code[i] == '\n') {
                    if (cur >= lineNo - 2 && cur <= lineNo + 2) std::printf("  %4d| %.*s\n", cur + 1, (int)(i - start), code.c_str() + start);
                    ++cur;
                    start = i + 1;
                }
            }
        }
    }
    if (err) err->Release();
    if (blob) blob->Release();
    return SUCCEEDED(hr);
}

static State BaseState() {
    State st;
    st.activeTevStages = 1;
    // Stadio 0 classico: texel * colore raster (RGBA), clamp.
    st.tevStages[0].texEnable = true;
    st.tevStages[0].texMap = 0;
    st.tevStages[0].texCoord = 0;
    st.tevStages[0].rasChan = 0;
    st.tevStages[0].colorInA = 15; st.tevStages[0].colorInB = 8; st.tevStages[0].colorInC = 10; st.tevStages[0].colorInD = 15;
    st.tevStages[0].colorBias = 0; st.tevStages[0].colorOp = 0; st.tevStages[0].colorScale = 0; st.tevStages[0].colorClamp = 1;
    st.tevStages[0].alphaInA = 7; st.tevStages[0].alphaInB = 4; st.tevStages[0].alphaInC = 5; st.tevStages[0].alphaInD = 7;
    st.tevStages[0].alphaBias = 0; st.tevStages[0].alphaOp = 0; st.tevStages[0].alphaScale = 0; st.tevStages[0].alphaClamp = 1;
    st.stageReadsTex[0] = true;
    st.stageReadsRas[0] = true;
    st.textures[0].width = 64; st.textures[0].height = 64; st.textures[0].format = 6;
    st.textures[0].magFilter = 1; st.textures[0].minFilter = 1; st.textures[0].mipmapFilter = 2;
    return st;
}

int main() {
    // Mapping blend GX -> D3D12 (convenzione GX: 2/3 scambiano sorgente/destinazione).
    CHECK(GxD3d12Backend::BlendFactorSrc(4) == D3D12_BLEND_SRC_ALPHA, "blend src 4 = SRC_ALPHA");
    CHECK(GxD3d12Backend::BlendFactorSrc(2) == D3D12_BLEND_DEST_COLOR, "blend src 2 = DEST_COLOR");
    CHECK(GxD3d12Backend::BlendFactorDst(5) == D3D12_BLEND_INV_SRC_ALPHA, "blend dst 5 = INV_SRC_ALPHA");
    CHECK(GxD3d12Backend::BlendFactorDst(2) == D3D12_BLEND_SRC_COLOR, "blend dst 2 = SRC_COLOR");
    CHECK(GxD3d12Backend::BlendFactorSrc(0) == D3D12_BLEND_ZERO, "blend src 0 = ZERO");
    CHECK(GxD3d12Backend::BlendFactorDst(1) == D3D12_BLEND_ONE, "blend dst 1 = ONE");
    // ZMODE -> comparison func.
    CHECK(GxD3d12Backend::ZFunc(0) == D3D12_COMPARISON_FUNC_NEVER, "z 0 = NEVER");
    CHECK(GxD3d12Backend::ZFunc(3) == D3D12_COMPARISON_FUNC_LESS_EQUAL, "z 3 = LESS_EQUAL");
    CHECK(GxD3d12Backend::ZFunc(7) == D3D12_COMPARISON_FUNC_ALWAYS, "z 7 = ALWAYS");
    // Filtri sampler.
    GXTextureState tx{};
    tx.magFilter = 1; tx.minFilter = 1; tx.mipmapFilter = 2;
    CHECK(GxD3d12Backend::SamplerFilter(true, tx) == D3D12_FILTER_MIN_MAG_MIP_LINEAR, "sampler linear+mip linear");
    tx.mipmapFilter = 1;
    CHECK(GxD3d12Backend::SamplerFilter(true, tx) == D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT, "sampler linear+mip point");
    tx.magFilter = 0; tx.minFilter = 0;
    CHECK(GxD3d12Backend::SamplerFilter(true, tx) == D3D12_FILTER_MIN_MAG_MIP_POINT, "sampler point");
    CHECK(GxD3d12Backend::SamplerFilter(false, tx) == D3D12_FILTER_MIN_MAG_MIP_POINT, "sampler filtro disabilitato = point");

    // Config backend.
    CHECK(GxBackendIsD3d12("d3d12"), "config gx_backend d3d12");
    CHECK(GxBackendIsD3d12("DX12"), "config gx_backend DX12 (case-insensitive)");
    CHECK(!GxBackendIsD3d12("cpu"), "config gx_backend cpu escluso");
    CHECK(!GxBackendIsD3d12(""), "config gx_backend vuoto escluso");

    // Codegen + compilazione reale degli shader per tre stati rappresentativi.
    {
        State st = BaseState();
        const std::string code = GxD3d12Backend::GenerateShader(st);
        CHECK(code.find("TevOpF") != std::string::npos, "shader base contiene TevOpF");
        CHECK(code.find("tex0.Sample(samp0") != std::string::npos, "shader base campiona tex0/samp0");
        CHECK(code.find("discard") != std::string::npos, "shader base ha alpha-test con discard");
        CHECK(Compiles(code, "VSMain", "vs_5_0"), "shader base VS compila (vs_5_0)");
        CHECK(Compiles(code, "PSMain", "ps_5_0"), "shader base PS compila (ps_5_0)");
        CHECK(GxD3d12Backend::StateKey(st) == GxD3d12Backend::StateKey(st), "chiave PSO stabile");
        State st2 = st;
        st2.blendEnable = true;
        CHECK(GxD3d12Backend::StateKey(st) != GxD3d12Backend::StateKey(st2), "chiave PSO cambia con blend");
    }
    {
        // Compare mode (bias=3) + fog prospettico + EFB RGB565, due stadi.
        State st = BaseState();
        st.activeTevStages = 2;
        st.tevStages[0].colorBias = 3; st.tevStages[0].colorScale = 3; st.tevStages[0].colorOp = 0;
        st.tevStages[1] = st.tevStages[0];
        st.tevStages[1].colorBias = 0;
        st.tevStages[1].texMap = 1; st.tevStages[1].texCoord = 1;
        st.tevStages[1].colorRegId = 1;
        st.stageReadsTex[1] = true;
        st.usesRegs123 = true;
        st.textures[1].width = 32; st.textures[1].height = 32; st.textures[1].format = 4;
        st.fogFsel = 4; st.fogProj = false;
        st.efbPixelFormat = 2;
        const std::string code = GxD3d12Backend::GenerateShader(st);
        CHECK(code.find("CmpRGBF(3,0,ca,cb)") != std::string::npos, "shader compare usa CmpRGBF RGB");
        CHECK(code.find("0xF8") != std::string::npos, "shader quantizza RGB565");
        CHECK(Compiles(code, "PSMain", "ps_5_0"), "shader compare/fog PS compila");
    }
    {
        // Texturing indiretto: bump da indTex0 + addPrev, RGBA6 con dithering.
        State st = BaseState();
        GXCommandProcessor::CachedTexture fakeTex;
        fakeTex.width = 16; fakeTex.height = 16;
        st.hasIndirect = true;
        st.numIndStages = 1;
        st.indStages[0].texMap = 2; st.indStages[0].texCoord = 0; st.indStages[0].scaleS = 1; st.indStages[0].scaleT = 1;
        st.indTex[0] = &fakeTex;
        st.tevStages[0].indStage = 0;
        st.tevStages[0].indFmt = 0;
        st.tevStages[0].indAlphaSel = 1;
        st.tevStages[0].indMtxSel = 1;
        st.tevStages[0].indWrapS = 1; st.tevStages[0].indWrapT = 1;
        st.indMtx[0].m[0][0] = 128; st.indMtx[0].scaleExp = 0;
        st.efbPixelFormat = 1; st.ditherEnabled = true;
        const std::string code = GxD3d12Backend::GenerateShader(st);
        CHECK(code.find("indTex0.Sample(indSamp0") != std::string::npos, "shader indiretto campiona indTex0");
        CHECK(code.find("ShiftScaleF") != std::string::npos, "shader indiretto usa ShiftScaleF");
        CHECK(code.find("biasGc") != std::string::npos, "shader RGBA6 applica dithering");
        CHECK(Compiles(code, "PSMain", "ps_5_0"), "shader indiretto/dither PS compila");
    }
    {
        // gx_filter=fast: campionamento forzato al livello 0.
        State st = BaseState();
        st.textureFilterEnabled = false;
        const std::string code = GxD3d12Backend::GenerateShader(st);
        CHECK(code.find("SampleLevel(samp0") != std::string::npos, "shader filtro off usa SampleLevel 0");
        CHECK(Compiles(code, "PSMain", "ps_5_0"), "shader filtro off PS compila");
    }

    if (g_Fail) { std::printf("test_gx_d3d12: %d FAIL\n", g_Fail); return 1; }
    std::printf("test_gx_d3d12: tutti i check superati\n");
    return 0;
}
