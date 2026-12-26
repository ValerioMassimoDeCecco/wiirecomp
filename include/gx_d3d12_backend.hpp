#pragma once
// Backend GX hardware per Windows (DirectX 12).
//
// Il front-end GX resta su CPU (FIFO/CP/XF: decodifica vertici, trasformazioni,
// normali e illuminazione per-vertice, come in Dolphin). Questo backend esegue
// invece sulla GPU DirectX 12: rasterizzazione dei triangoli gia' trasformati,
// stadi TEV (con texturing indiretto), alpha-test, fog, quantizzazione EFB
// (RGB8/RGB565/RGBA6 + dithering), blend e depth-test, in un render target EFB
// (colore RGBA8 + depth D32). Le copie EFB->XFB e GX_CopyTex continuano a leggere
// efbColor/efbDepth24: prima di ogni lettura GXCommandProcessor forza il readback
// (SyncHwToCpu), e dopo i disegni CPU legacy (linee/punti) ricarica l'EFB su GPU.
// Contratto tutto-o-niente: SubmitTriangles disegna tutto o ritorna false senza
// aver disegnato nulla, e il chiamante ripiega sul rasterizzatore CPU.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "gx_fifo.hpp"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace WiiPort {

class GxD3d12Backend : public GXCommandProcessor::IGxHwBackend {
public:
    using State = GXCommandProcessor::GxHwState;
    using Tri = GXCommandProcessor::GxHwTri;
    using CxTex = GXCommandProcessor::CachedTexture;

    std::function<void(const char*)> logFn;

    struct Stats {
        uint64_t submits = 0, tris = 0, readbacks = 0, uploads = 0, clears = 0;
        uint64_t psoCreated = 0, texCreated = 0, fallbacks = 0;
    };
    Stats stats;

    bool IsReady() const override { return ready; }

    // --- Mapping puri (testabili senza device) ---

    // Fattori di blend GX (BP CMODE0): 0=zero 1=one 2=srcColor(dst) 3=invSrcColor(dst)
    // 4=srcAlpha 5=invSrcAlpha 6=dstAlpha 7=invDstAlpha. Per il fattore sorgente il
    // codice 2/3 indica il colore di destinazione e viceversa (convenzione GX).
    static D3D12_BLEND BlendFactorSrc(uint8_t f) {
        switch (f & 7u) {
            case 0: return D3D12_BLEND_ZERO;
            case 1: return D3D12_BLEND_ONE;
            case 2: return D3D12_BLEND_DEST_COLOR;
            case 3: return D3D12_BLEND_INV_DEST_COLOR;
            case 4: return D3D12_BLEND_SRC_ALPHA;
            case 5: return D3D12_BLEND_INV_SRC_ALPHA;
            case 6: return D3D12_BLEND_DEST_ALPHA;
            default: return D3D12_BLEND_INV_DEST_ALPHA;
        }
    }
    static D3D12_BLEND BlendFactorDst(uint8_t f) {
        switch (f & 7u) {
            case 0: return D3D12_BLEND_ZERO;
            case 1: return D3D12_BLEND_ONE;
            case 2: return D3D12_BLEND_SRC_COLOR;
            case 3: return D3D12_BLEND_INV_SRC_COLOR;
            case 4: return D3D12_BLEND_SRC_ALPHA;
            case 5: return D3D12_BLEND_INV_SRC_ALPHA;
            case 6: return D3D12_BLEND_DEST_ALPHA;
            default: return D3D12_BLEND_INV_DEST_ALPHA;
        }
    }
    // GX ZMODE zFunc: 0=never 1=less 2=equal 3=less-equal 4=greater 5=not-equal 6=greater-equal 7=always
    static D3D12_COMPARISON_FUNC ZFunc(uint8_t f) {
        switch (f & 7u) {
            case 0: return D3D12_COMPARISON_FUNC_NEVER;
            case 1: return D3D12_COMPARISON_FUNC_LESS;
            case 2: return D3D12_COMPARISON_FUNC_EQUAL;
            case 3: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
            case 4: return D3D12_COMPARISON_FUNC_GREATER;
            case 5: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
            case 6: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            default: return D3D12_COMPARISON_FUNC_ALWAYS;
        }
    }
    static D3D12_FILTER SamplerFilter(bool filterEnabled, const GXTextureState& tx) {
        struct Row { bool magLin, minLin; uint8_t mip; D3D12_FILTER f; };
        static const Row kRows[] = {
            {true,  true,  2, D3D12_FILTER_MIN_MAG_MIP_LINEAR},
            {true,  true,  1, D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT},
            {true,  true,  0, D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT},
            {true,  false, 2, D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR},
            {true,  false, 1, D3D12_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT},
            {true,  false, 0, D3D12_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT},
            {false, true,  2, D3D12_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR},
            {false, true,  1, D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT},
            {false, true,  0, D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT},
            {false, false, 2, D3D12_FILTER_MIN_MAG_MIP_POINT},
            {false, false, 1, D3D12_FILTER_MIN_MAG_MIP_POINT},
            {false, false, 0, D3D12_FILTER_MIN_MAG_MIP_POINT},
        };
        if (!filterEnabled) return D3D12_FILTER_MIN_MAG_MIP_POINT;
        const bool magLin = tx.magFilter != 0, minLin = tx.minFilter != 0;
        const uint8_t mip = std::min<uint8_t>(tx.mipmapFilter, 2);
        for (const Row& r : kRows) if (r.magLin == magLin && r.minLin == minLin && r.mip == mip) return r.f;
        return D3D12_FILTER_MIN_MAG_MIP_POINT;
    }

    // Chiave PSO: codice shader generato + blend/z/write-mask (lo scissor e' stato RS).
    static std::string StateKey(const State& st) {
        std::string k = GenerateShader(st);
        auto add = [&](uint32_t v) { k.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
        add(st.blendEnable ? 1u : 0u);
        add(BlendFactorSrc(st.srcFactor));
        add(BlendFactorDst(st.dstFactor));
        add(st.blendSubtract & 1u);
        add(st.colorUpdate ? 1u : 0u);
        add(st.alphaUpdate ? 1u : 0u);
        add(st.efbPixelFormat);
        add(st.zEnable ? 1u : 0u);
        add(st.zUpdate ? 1u : 0u);
        add(ZFunc(st.zFunc));
        return k;
    }

    // Genera il sorgente HLSL (VS+PS) che replica la pipeline TEV/PE di uno stato GX:
    // stadi TEV generici (bias/op/scale/clamp, compare, registri, costanti, swap),
    // texturing indiretto, alpha-test, fog, quantizzazione/dithering EFB.
    static std::string GenerateShader(const State& st) {
        auto num = [](double v) {
            char b[40];
            std::snprintf(b, sizeof(b), "%.9g", v);
            return std::string(b);
        };
        const uint8_t nStages = std::min<uint8_t>(st.activeTevStages, 16);
        const bool fogActive = (st.fogFsel == 2 || (st.fogFsel >= 4 && st.fogFsel <= 7));

        auto colorExpr = [&](uint8_t sel, int s) -> std::string {
            const bool ras = st.stageReadsRas[s];
            switch (sel & 15u) {
                case 0: return "regs[0].rgb";
                case 1: return "float3(regs[0].a,regs[0].a,regs[0].a)";
                case 2: return "regs[1].rgb";
                case 3: return "float3(regs[1].a,regs[1].a,regs[1].a)";
                case 4: return "regs[2].rgb";
                case 5: return "float3(regs[2].a,regs[2].a,regs[2].a)";
                case 6: return "regs[3].rgb";
                case 7: return "float3(regs[3].a,regs[3].a,regs[3].a)";
                case 8: return "texc.rgb";
                case 9: return "float3(texc.a,texc.a,texc.a)";
                case 10: return ras ? "rasS.rgb" : "regs[0].rgb";
                case 11: return ras ? "float3(rasS.a,rasS.a,rasS.a)" : "float3(regs[0].a,regs[0].a,regs[0].a)";
                case 12: return "float3(255.0,255.0,255.0)";
                case 13: return "float3(128.0,128.0,128.0)";
                case 14: return "konstS.rgb";
                default: return "float3(0.0,0.0,0.0)";
            }
        };
        auto alphaExpr = [&](uint8_t sel, int s) -> std::string {
            const bool ras = st.stageReadsRas[s];
            switch (sel & 7u) {
                case 0: return "regs[0].a";
                case 1: return "regs[1].a";
                case 2: return "regs[2].a";
                case 3: return "regs[3].a";
                case 4: return "texc.a";
                case 5: return ras ? "rasS.a" : "regs[0].a";
                case 6: return "konstS.a";
                default: return "0.0";
            }
        };
        auto swizzle = [&](const char* var, const uint8_t* sw) {
            std::string e = "float4(";
            for (int k = 0; k < 4; ++k) {
                if (k) e += ",";
                e += var;
                e += '.';
                e += "rgba"[sw[k] & 3u];
                e += "*255.0";
            }
            e += ")";
            return e;
        };
        auto sampleTex = [&](int s, const std::string& uvVar) {
            const auto& ts = st.tevStages[s];
            const std::string tn = "tex" + std::to_string(ts.texMap & 7u);
            const std::string sn = "samp" + std::to_string(ts.texMap & 7u);
            if (!st.textureFilterEnabled) return tn + ".SampleLevel(" + sn + "," + uvVar + ",0.0)";
            return tn + ".Sample(" + sn + "," + uvVar + ")";
        };
        auto texDims = [&](int s, uint32_t& w, uint32_t& h) {
            w = std::max<uint32_t>(1, st.textures[st.tevStages[s].texMap & 7u].width);
            h = std::max<uint32_t>(1, st.textures[st.tevStages[s].texMap & 7u].height);
            if (st.stageTex[s]) { w = std::max<uint32_t>(1, st.stageTex[s]->width); h = std::max<uint32_t>(1, st.stageTex[s]->height); }
        };

        std::string code;
        code += "cbuffer GxConst : register(b0) {\n"
                "    float4 tevReg[4];\n"
                "    float4 konstArr[16];\n"
                "    float4 fogColorA;\n"
                "    float4 fogParamsA;\n"
                "    float4 fogRangeKArr[3];\n"
                "    float4 fogMiscA;\n"
                "    float4 fogRangeA;\n"
                "    float4 alphaTestA;\n"
                "    float4 alphaMiscA;\n"
                "};\n";
        for (int i = 0; i < 8; ++i) {
            code += "Texture2D tex" + std::to_string(i) + " : register(t" + std::to_string(i) + ");\n";
            code += "SamplerState samp" + std::to_string(i) + " : register(s" + std::to_string(i) + ");\n";
        }
        for (int i = 0; i < 4; ++i) {
            code += "Texture2D indTex" + std::to_string(i) + " : register(t" + std::to_string(8 + i) + ");\n";
            code += "SamplerState indSamp" + std::to_string(i) + " : register(s" + std::to_string(8 + i) + ");\n";
        }
        code +=
            "float Mul255f(float a, float b) { return a * b * (1.0/255.0); }\n"
            "float TevOpF(float a, float b, float c, float d, int bias, int op, int scale, int cl) {\n"
            "    float lerp = ((255.0 - c) * a + c * b) * (1.0/255.0);\n"
            "    float r = (op == 0) ? (d + lerp) : (d - lerp);\n"
            "    if (bias == 1) r += 128.0; else if (bias == 2) r -= 128.0;\n"
            "    if (scale == 1) r *= 2.0; else if (scale == 2) r *= 4.0; else if (scale == 3) r *= 0.5;\n"
            "    if (cl != 0) r = clamp(r, 0.0, 255.0);\n"
            "    return r;\n"
            "}\n"
            "int CmpRGBF(int scale, int op, float3 ca, float3 cb) {\n"
            "    if (scale == 3) {\n"
            "        int m = 0;\n"
            "        if ((op == 0) ? (ca.r > cb.r) : (ca.r == cb.r)) m |= 1;\n"
            "        if ((op == 0) ? (ca.g > cb.g) : (ca.g == cb.g)) m |= 2;\n"
            "        if ((op == 0) ? (ca.b > cb.b) : (ca.b == cb.b)) m |= 4;\n"
            "        return m;\n"
            "    }\n"
            "    int a = ((int)ca.r) & 0xFF; int b = ((int)cb.r) & 0xFF;\n"
            "    if (scale >= 1) { a |= (((int)ca.g) & 0xFF) << 8; b |= (((int)cb.g) & 0xFF) << 8; }\n"
            "    if (scale >= 2) { a |= (((int)ca.b) & 0xFF) << 16; b |= (((int)cb.b) & 0xFF) << 16; }\n"
            "    return ((op == 0) ? (a > b) : (a == b)) ? 7 : 0;\n"
            "}\n"
            "bool AlphaCmpF(float a, float ref, int comp) {\n"
            "    switch (comp) {\n"
            "        case 0: return false;\n"
            "        case 1: return a < ref;\n"
            "        case 2: return a == ref;\n"
            "        case 3: return a <= ref;\n"
            "        case 4: return a > ref;\n"
            "        case 5: return a != ref;\n"
            "        case 6: return a >= ref;\n"
            "        default: return true;\n"
            "    }\n"
            "}\n"
            "int IndWrapF(int c, int mode) {\n"
            "    if (mode == 0) return c;\n"
            "    if (mode < 6) return c & (int)(0xFFFEu >> mode);\n"
            "    return 0;\n"
            "}\n"
            "int ShiftScaleF(int v, int sh) {\n"
            "    float f = (float)v * (sh >= 0 ? exp2((float)sh) : (1.0/exp2((float)(-sh))));\n"
            "    return (int)floor(f);\n"
            "}\n";
        // Accessor fog-range K (costanti nel CB, indice dinamico non ammesso su float4).
        code += "float FogK(int i) {\n";
        for (int i = 0; i < 12; ++i) {
            code += "    if (i == " + std::to_string(i) + ") return fogRangeKArr[" + std::to_string(i / 4) + "]." + "xyzw"[i % 4] + ";\n";
        }
        code += "    return 0.0;\n}\n";
        code +=
            "struct VSOut {\n"
            "    float4 pos : SV_POSITION;\n"
            "    float4 col0 : COLOR0;\n"
            "    float4 col1 : COLOR1;\n";
        for (int i = 0; i < 8; ++i) code += "    float2 uv" + std::to_string(i) + " : TEXCOORD" + std::to_string(i) + ";\n";
        code +=
            "};\n"
            "struct VSIn {\n"
            "    float4 pos : POSITION;\n"
            "    float4 col0 : COLOR0;\n"
            "    float4 col1 : COLOR1;\n";
        for (int i = 0; i < 8; ++i) code += "    float2 uv" + std::to_string(i) + " : TEXCOORD" + std::to_string(i) + ";\n";
        code +=
            "};\n"
            "VSOut VSMain(VSIn i) {\n"
            "    VSOut o;\n"
            "    o.pos = i.pos; o.col0 = i.col0; o.col1 = i.col1;\n";
        for (int i = 0; i < 8; ++i) code += "    o.uv" + std::to_string(i) + " = i.uv" + std::to_string(i) + ";\n";
        code += "    return o;\n}\n";

        // Firma PS: parametri piatti (SV_POSITION separato dal struct di varying).
        code += "float4 PSMain(float4 spos : SV_POSITION, float4 col0 : COLOR0, float4 col1 : COLOR1";
        for (int i = 0; i < 8; ++i) code += ", float2 uv" + std::to_string(i) + " : TEXCOORD" + std::to_string(i);
        code += ") : SV_Target {\n";
        code += "    float4 regs[4];\n";
        for (int i = 0; i < 4; ++i) code += "    regs[" + std::to_string(i) + "] = tevReg[" + std::to_string(i) + "];\n";

        if (st.hasIndirect) {
            const uint8_t nInd = std::min<uint8_t>(st.numIndStages, 4);
            for (uint8_t b = 0; b < nInd; ++b) {
                // Valori azzerati se la texture indiretta non e' legata (come indRaw su CPU).
                code += "    int indRawA" + std::to_string(b) + " = 0;\n";
                code += "    int indRawB" + std::to_string(b) + " = 0;\n";
                code += "    int indRawG" + std::to_string(b) + " = 0;\n";
                if (!st.indTex[b]) continue;
                const auto& cfg = st.indStages[b];
                const double invS = std::exp2(-(double)(cfg.scaleS & 0xFu));
                const double invT = std::exp2(-(double)(cfg.scaleT & 0xFu));
                const std::string uvVar = "uv" + std::to_string(cfg.texCoord & 7u);
                const std::string samp = st.textureFilterEnabled
                    ? ("indTex" + std::to_string(b) + ".Sample(indSamp" + std::to_string(b) + ",float2(" + uvVar + ".x*" + num(invS) + "," + uvVar + ".y*" + num(invT) + "))")
                    : ("indTex" + std::to_string(b) + ".SampleLevel(indSamp" + std::to_string(b) + ",float2(" + uvVar + ".x*" + num(invS) + "," + uvVar + ".y*" + num(invT) + "),0.0)");
                code += "    float4 indPx" + std::to_string(b) + " = " + samp + ";\n";
                code += "    indRawA" + std::to_string(b) + " = (int)(indPx" + std::to_string(b) + ".a*255.0+0.5);\n";
                code += "    indRawB" + std::to_string(b) + " = (int)(indPx" + std::to_string(b) + ".b*255.0+0.5);\n";
                code += "    indRawG" + std::to_string(b) + " = (int)(indPx" + std::to_string(b) + ".g*255.0+0.5);\n";
            }
            code += "    int prevTcS = 0, prevTcT = 0, alphaBumpGc = 0;\n";
        }

        for (uint8_t s = 0; s < nStages; ++s) {
            const auto& ts = st.tevStages[s];
            code += "    {\n";
            if (st.hasIndirect) {
                uint32_t tw, th;
                texDims(s, tw, th);
                const std::string uvVar = "uv" + std::to_string(ts.texCoord & 7u);
                code += "        int baseS = (int)clamp(floor(" + uvVar + ".x*" + num((double)tw * 128.0) + "), -536870912.0, 536870911.0);\n";
                code += "        int baseT = (int)clamp(floor(" + uvVar + ".y*" + num((double)th * 128.0) + "), -536870912.0, 536870911.0);\n";
                code += "        int dS = 0, dT = 0;\n";
                if (ts.indStage < st.numIndStages) {
                    const int b = ts.indStage;
                    if (ts.indAlphaSel != 0) {
                        code += "        { int rc = indRaw" + std::string(ts.indAlphaSel == 1 ? "A" : ts.indAlphaSel == 2 ? "B" : "G") + std::to_string(b) + ";\n";
                        code += "          switch (" + std::to_string(ts.indFmt & 3u) + ") { case 0: alphaBumpGc = rc & 0xF8; break; case 1: alphaBumpGc = (rc << 5) & 0xE0; break; case 2: alphaBumpGc = (rc << 4) & 0xF0; break; default: alphaBumpGc = (rc << 3) & 0xF8; break; } }\n";
                    }
                    if (ts.indMtxSel != 0) {
                        if (ts.indFmt == 0) {
                            code += "        int iv0 = indRawA" + std::to_string(b) + ((ts.indBias & 1u) ? " - 128" : "") + ";\n";
                            code += "        int iv1 = indRawB" + std::to_string(b) + ((ts.indBias & 2u) ? " - 128" : "") + ";\n";
                            code += "        int iv2 = indRawG" + std::to_string(b) + ((ts.indBias & 4u) ? " - 128" : "") + ";\n";
                        } else {
                            const int rsh = 2 + (ts.indFmt & 3u);
                            code += "        int iv0 = (indRawA" + std::to_string(b) + " >> " + std::to_string(rsh) + ")" + ((ts.indBias & 1u) ? " + 1" : "") + ";\n";
                            code += "        int iv1 = (indRawB" + std::to_string(b) + " >> " + std::to_string(rsh) + ")" + ((ts.indBias & 2u) ? " + 1" : "") + ";\n";
                            code += "        int iv2 = (indRawG" + std::to_string(b) + " >> " + std::to_string(rsh) + ")" + ((ts.indBias & 4u) ? " + 1" : "") + ";\n";
                        }
                        if (ts.indMtxSel >= 1 && ts.indMtxSel <= 3) {
                            const auto& m = st.indMtx[ts.indMtxSel - 1];
                            code += "        int rS = " + std::to_string(m.m[0][0]) + "*iv0 + " + std::to_string(m.m[0][1]) + "*iv1 + " + std::to_string(m.m[0][2]) + "*iv2;\n";
                            code += "        int rT = " + std::to_string(m.m[1][0]) + "*iv0 + " + std::to_string(m.m[1][1]) + "*iv1 + " + std::to_string(m.m[1][2]) + "*iv2;\n";
                            code += "        dS = ShiftScaleF(rS, " + std::to_string(m.scaleExp - 3) + ");\n";
                            code += "        dT = ShiftScaleF(rT, " + std::to_string(m.scaleExp - 3) + ");\n";
                        } else if (ts.indMtxSel >= 5 && ts.indMtxSel <= 7) {
                            const int sh = st.indMtx[ts.indMtxSel - 5].scaleExp - 8;
                            code += "        dS = ShiftScaleF(baseS*iv0, " + std::to_string(sh) + ");\n";
                            code += "        dT = ShiftScaleF(baseT*iv0, " + std::to_string(sh) + ");\n";
                        } else if (ts.indMtxSel >= 9 && ts.indMtxSel <= 11) {
                            const int sh = st.indMtx[ts.indMtxSel - 9].scaleExp - 8;
                            code += "        dS = ShiftScaleF(baseS*iv1, " + std::to_string(sh) + ");\n";
                            code += "        dT = ShiftScaleF(baseT*iv1, " + std::to_string(sh) + ");\n";
                        }
                    }
                }
                code += "        int curS = IndWrapF(baseS, " + std::to_string(ts.indWrapS) + ") + dS;\n";
                code += "        int curT = IndWrapF(baseT, " + std::to_string(ts.indWrapT) + ") + dT;\n";
                if (ts.indAddPrev) code += "        curS += prevTcS; curT += prevTcT;\n";
                code += "        prevTcS = curS; prevTcT = curT;\n";
                code += "        float2 suvS = float2((float)curS/" + num((double)tw * 128.0) + ", (float)curT/" + num((double)th * 128.0) + ");\n";
            }

            // texc (con swap) e rasS (con swap / canale indiretto bump).
            code += "        float4 texc = float4(255.0,255.0,255.0,255.0);\n";
            if (st.stageReadsTex[s]) {
                std::string sample;
                if (st.hasIndirect) sample = sampleTex(s, "suvS");
                else sample = sampleTex(s, "uv" + std::to_string(ts.texCoord & 7u));
                code += "        float4 rawTex = (" + sample + ");\n"; // swizzle() applica il *255
                const uint8_t* tsw = st.swapTable[ts.tswap & 3u];
                code += "        texc = " + swizzle("rawTex", tsw) + ";\n";
            }
            code += "        float4 rasS = regs[0];\n";
            if (ts.rasChan == 5 || ts.rasChan == 6) {
                code += "        { int ab = alphaBumpGc" + std::string(ts.rasChan == 6 ? " | (alphaBumpGc >> 5)" : "") + "; rasS = float4((float)ab,(float)ab,(float)ab,(float)ab); }\n";
            } else if (st.stageReadsRas[s]) {
                const char* var = (ts.rasChan == 1) ? "col1" : "col0";
                const uint8_t* rsw = st.swapTable[ts.rswap & 3u];
                code += "        rasS = " + swizzle(var, rsw) + ";\n";
            }
            code += "        float4 konstS = konstArr[" + std::to_string(s) + "];\n";
            code += "        float3 ca = " + colorExpr(ts.colorInA, s) + ";\n";
            code += "        float3 cb = " + colorExpr(ts.colorInB, s) + ";\n";
            code += "        float3 cc = " + colorExpr(ts.colorInC, s) + ";\n";
            code += "        float3 cd = " + colorExpr(ts.colorInD, s) + ";\n";
            if (ts.colorBias == 3) {
                code += "        int cmaskGc = CmpRGBF(" + std::to_string(ts.colorScale) + "," + std::to_string(ts.colorOp) + ",ca,cb);\n";
                code += "        float3 nrC = cd + float3((cmaskGc&1)!=0?cc.r:0.0,(cmaskGc&2)!=0?cc.g:0.0,(cmaskGc&4)!=0?cc.b:0.0);\n";
                if (ts.colorClamp) code += "        nrC = clamp(nrC,0.0,255.0);\n";
            } else {
                const std::string tail = "," + std::to_string(ts.colorBias) + "," + std::to_string(ts.colorOp) + "," + std::to_string(ts.colorScale) + "," + std::to_string(ts.colorClamp) + ")";
                code += "        float3 nrC = float3(TevOpF(ca.r,cb.r,cc.r,cd.r" + tail + ",TevOpF(ca.g,cb.g,cc.g,cd.g" + tail + ",TevOpF(ca.b,cb.b,cc.b,cd.b" + tail + ");\n";
            }
            code += "        float aa = " + alphaExpr(ts.alphaInA, s) + ";\n";
            code += "        float ab = " + alphaExpr(ts.alphaInB, s) + ";\n";
            code += "        float ac = " + alphaExpr(ts.alphaInC, s) + ";\n";
            code += "        float ad = " + alphaExpr(ts.alphaInD, s) + ";\n";
            if (ts.alphaBias == 3) {
                if (ts.alphaScale == 3) {
                    code += "        int amaskGc = (((" + std::to_string(ts.alphaOp) + " == 0) ? (aa > ab) : (aa == ab)) ? 1 : 0);\n";
                } else {
                    code += "        int amaskGc = CmpRGBF(" + std::to_string(ts.alphaScale) + "," + std::to_string(ts.alphaOp) + ",ca,cb) & 1;\n";
                }
                code += "        float nrA = ad + (amaskGc != 0 ? ac : 0.0);\n";
                if (ts.alphaClamp) code += "        nrA = clamp(nrA,0.0,255.0);\n";
            } else {
                const std::string tail = "," + std::to_string(ts.alphaBias) + "," + std::to_string(ts.alphaOp) + "," + std::to_string(ts.alphaScale) + "," + std::to_string(ts.alphaClamp) + ")";
                code += "        float nrA = TevOpF(aa,ab,ac,ad" + tail + ";\n";
            }
            const int destC = st.usesRegs123 ? (ts.colorRegId & 3u) : 0;
            const int destA = st.usesRegs123 ? (ts.alphaRegId & 3u) : 0;
            code += "        regs[" + std::to_string(destC) + "].rgb = nrC;\n";
            code += "        regs[" + std::to_string(destA) + "].a = nrA;\n";
            code += "    }\n";
        }

        code += "    float3 outC = clamp(regs[0].rgb, 0.0, 255.0);\n";
        code += "    float outA = clamp(regs[0].a, 0.0, 255.0);\n";
        // Alpha-test GX (ALPHAFUNC): scarto del frammento se il confronto fallisce.
        code += "    { bool p0 = AlphaCmpF(outA, alphaTestA.x, (int)alphaTestA.z);\n";
        code += "      bool p1 = AlphaCmpF(outA, alphaTestA.y, (int)alphaTestA.w);\n";
        code += "      int lgGc = (int)alphaMiscA.x;\n";
        code += "      bool showGc = (lgGc == 0) ? (p0 && p1) : (lgGc == 1) ? (p0 || p1) : (lgGc == 2) ? (p0 != p1) : (p0 == p1);\n";
        code += "      if (!showGc) discard; }\n";
        if (fogActive) {
            code +=
                "    { float z24Gc = spos.z * 16777215.0;\n"
                "      float zeGc;\n"
                "      if (fogMiscA.x > 0.5) { zeGc = fogParamsA.x * (z24Gc * (1.0/16777216.0)); }\n"
                "      else { int zsGc = (fogParamsA.w < 24.0) ? ((int)z24Gc >> (int)fogParamsA.w) : 0;\n"
                "             int denGc = (int)fogParamsA.z - zsGc;\n"
                "             zeGc = (denGc > 0) ? (fogParamsA.x * 16777216.0 / (float)denGc) : (fogParamsA.x >= 0.0 ? (fogParamsA.y + 1.0) : fogParamsA.y); }\n"
                "      if (fogMiscA.z > 0.5 && fogRangeA.y > 0.0) {\n"
                "          float ofsGc = 2.0 * (spos.x / fogRangeA.y) - 1.0 - fogRangeA.x;\n"
                "          float fidxGc = clamp(9.0 - abs(ofsGc) * 9.0, 0.0, 9.0);\n"
                "          int ilGc = (int)fidxGc; int iuGc = min(ilGc + 1, 11);\n"
                "          float klGc = FogK(ilGc), kuGc = FogK(iuGc);\n"
                "          float kkGc = klGc + (kuGc - klGc) * (fidxGc - (float)ilGc);\n"
                "          if (kkGc > 0.0) zeGc *= sqrt(ofsGc * ofsGc + kkGc * kkGc) / kkGc;\n"
                "      }\n"
                "      float fkGc = clamp(zeGc - fogParamsA.y, 0.0, 1.0);\n"
                "      float fwGc = 0.0;\n"
                "      switch ((int)fogMiscA.y) {\n"
                "          case 2: fwGc = fkGc; break;\n"
                "          case 4: fwGc = 1.0 - exp2(-8.0 * fkGc); break;\n"
                "          case 5: fwGc = 1.0 - exp2(-8.0 * fkGc * fkGc); break;\n"
                "          case 6: { float uGc = 1.0 - fkGc; fwGc = exp2(-8.0 * uGc); break; }\n"
                "          case 7: { float uGc = 1.0 - fkGc; fwGc = exp2(-8.0 * uGc * uGc); break; }\n"
                "          default: fwGc = 0.0; break;\n"
                "      }\n"
                "      fwGc = clamp(fwGc, 0.0, 1.0);\n"
                "      outC = outC * (1.0 - fwGc) + fogColorA.rgb * fwGc;\n"
                "    }\n";
        }
        // Quantizzazione al formato pixel EFB (BP PECONTROL) + dithering RGBA6.
        if (st.efbPixelFormat == 0) {
            // RGB8: nessun alpha memorizzato, ma il blend hardware deve usare l'alpha TEV
            // originale (come la CPU): non forzare outA qui.
        } else if (st.efbPixelFormat == 2) {
            code += "    { int r8 = (int)floor(clamp(outC.r,0.0,255.0)+0.5); int g8 = (int)floor(clamp(outC.g,0.0,255.0)+0.5); int b8 = (int)floor(clamp(outC.b,0.0,255.0)+0.5);\n"
                    "      outC = float3((float)((r8 & 0xF8) | (r8 >> 5)), (float)((g8 & 0xFC) | (g8 >> 6)), (float)((b8 & 0xF8) | (b8 >> 5))); }\n";
        } else if (st.efbPixelFormat == 1) {
            if (st.ditherEnabled) {
                code += "    { int iscGc = max(1, (int)fogRangeA.z); int lxGc = ((int)spos.x) / iscGc; int lyGc = ((int)spos.y) / iscGc;\n"
                        "      int biasGc = (((lxGc & 1) ^ (lyGc & 1)) << 1) + (lyGc & 1);\n"
                        "      int v8Gc[4]; v8Gc[0] = (int)floor(clamp(outC.r,0.0,255.0)+0.5); v8Gc[1] = (int)floor(clamp(outC.g,0.0,255.0)+0.5); v8Gc[2] = (int)floor(clamp(outC.b,0.0,255.0)+0.5); v8Gc[3] = (int)floor(clamp(outA,0.0,255.0)+0.5);\n"
                        "      int qGc[4];\n"
                        "      for (int kGc = 0; kGc < 4; ++kGc) { int dvGc = min(v8Gc[kGc] - (v8Gc[kGc] >> 6) + biasGc, 255) >> 2; qGc[kGc] = (dvGc << 2) | (dvGc >> 4); }\n"
                        "      outC = float3((float)qGc[0],(float)qGc[1],(float)qGc[2]); outA = (float)qGc[3]; }\n";
            } else {
                code += "    { int r8 = (int)floor(clamp(outC.r,0.0,255.0)+0.5); int g8 = (int)floor(clamp(outC.g,0.0,255.0)+0.5); int b8 = (int)floor(clamp(outC.b,0.0,255.0)+0.5); int a8 = (int)floor(clamp(outA,0.0,255.0)+0.5);\n"
                        "      outC = float3((float)((r8 & 0xFC) | (r8 >> 6)), (float)((g8 & 0xFC) | (g8 >> 6)), (float)((b8 & 0xFC) | (b8 >> 6)));\n"
                        "      outA = (float)((a8 & 0xFC) | (a8 >> 6)); }\n";
            }
        }
        code += "    return float4(outC * (1.0/255.0), outA * (1.0/255.0));\n";
        code += "}\n";
        return code;
    }

    // --- Interfaccia IGxHwBackend ---

    bool Initialize(ID3D12Device* dev, std::function<void(const char*)> log = nullptr) {
        device = dev;
        logFn = std::move(log);
        if (!device) return false;
        LogMsg("[GX-D3D12] Backend GX DirectX 12: creazione coda/liste/fence...");
        D3D12_COMMAND_QUEUE_DESC qd = {};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        auto failStep = [&](const char* what, HRESULT hr) {
            char b[160];
            std::snprintf(b, sizeof(b), "[GX-D3D12] Init fallita a %s (HRESULT 0x%08lX)", what, (unsigned long)hr);
            LogMsg(b);
            return false;
        };
        HRESULT hr = device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
        if (FAILED(hr)) return failStep("CreateCommandQueue", hr);
        hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
        if (FAILED(hr)) return failStep("CreateCommandAllocator", hr);
        hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&list));
        if (FAILED(hr)) return failStep("CreateCommandList", hr);
        list->Close();
        hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (FAILED(hr)) return failStep("CreateFence", hr);
        fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (!fenceEvent) return failStep("CreateEvent", E_FAIL);

        auto makeHeap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, bool visible, ID3D12DescriptorHeap** out) {
            D3D12_DESCRIPTOR_HEAP_DESC d = {};
            d.Type = type;
            d.NumDescriptors = n;
            d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            return SUCCEEDED(device->CreateDescriptorHeap(&d, IID_PPV_ARGS(out)));
        };
        if (!makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvHeapCount, true, &srvHeap)) return failStep("SRV heap", E_FAIL);
        if (!makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSampHeapCount, true, &sampHeap)) return failStep("Sampler heap", E_FAIL);
        if (!makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, false, &rtvHeap)) return failStep("RTV heap", E_FAIL);
        if (!makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, false, &dsvHeap)) return failStep("DSV heap", E_FAIL);
        srvDescSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        sampDescSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

        if (!CreateRootSignature()) return failStep("root signature", E_FAIL);
        ready = true; // serve a ClearEfb durante l'inizializzazione EFB qui sotto
        if (!CreateEfbResources()) { ready = false; return failStep("risorse EFB/clear", E_FAIL); }
        if (!CreateWhiteTexture()) { ready = false; return failStep("texture bianca", E_FAIL); }
        // Buffer costanti persistente (upload heap, Map permanente).
        cbCap = 1u << 20;
        if (!CreateUploadBuffer(cbCap, &cbRes, &cbMapped, true)) { ready = false; return failStep("buffer costanti", E_FAIL); }
        LogMsg("[GX-D3D12] Backend GX DirectX 12 inizializzato (EFB GPU, TEV in pixel shader)");
        return true;
    }

    ~GxD3d12Backend() {
        if (fence && queue) { WaitIdle(); }
        auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
        for (auto& kv : texByPtr) { rel(kv.second.res); }
        texByPtr.clear();
        rel(whiteTex.res);
        for (auto& kv : psoCache) { rel(kv.second); }
        psoCache.clear();
        rel(vbRes); rel(cbRes); rel(rbColor); rel(rbDepth); rel(upColor); rel(upDepth);
        rel(efbColorRes); rel(efbDepthRes);
        rel(rootSig); rel(srvHeap); rel(sampHeap); rel(rtvHeap); rel(dsvHeap);
        rel(list); rel(alloc); rel(queue); rel(fence);
        if (fenceEvent) { CloseHandle(fenceEvent); fenceEvent = nullptr; }
        ready = false;
    }

    bool SubmitTriangles(const Tri* tris, size_t count,
                         const State* states, size_t stateCount,
                         uint32_t efbW, uint32_t efbH) override {
        // Il device e' condiviso col presenter: serializza tutti gli accessi backend.
        std::lock_guard<std::mutex> lock(backendMtx);
        if (!ready || !tris || count == 0 || !states || stateCount == 0) return count == 0;
        auto fallback = [&](const char* why) {
            stats.fallbacks++;
            if (stats.fallbacks <= 20) {
                char b[256];
                std::snprintf(b, sizeof(b), "[GX-D3D12] fallback CPU #%llu: %s (tris=%zu stati=%zu runs=%zu efb=%ux%u)",
                              (unsigned long long)stats.fallbacks, why, count, stateCount, (size_t)0, efbW, efbH);
                LogMsg(b);
            }
            return false;
        };
        if (efbW == 0 || efbH == 0 || efbW > kMaxEfbW || efbH > kMaxEfbH) return fallback("dimensioni EFB");
        // Validazione indici stato (contratto tutto-o-niente) e conteggio run per il CB.
        size_t runCount = 0;
        for (size_t i = 0; i < count; ++i) {
            if (tris[i].stateIdx >= stateCount) return fallback("stateIdx fuori range");
            if (i == 0 || tris[i].stateIdx != tris[i - 1].stateIdx) ++runCount;
        }
        const size_t cbBytesRun = std::max<size_t>(Align256((UINT)sizeof(GxConstants)), 256);
        if (runCount * cbBytesRun > cbCap) return fallback("run troppi per il CB ring");
        if (runCount > kMaxSegPerSubmit) return fallback("troppi segmenti di stato per gli slot descrittore");
        struct SubmitGuard {
            GxD3d12Backend* b;
            ~SubmitGuard() { b->inSubmit = false; }
        };
        inSubmit = true;
        SubmitGuard submitGuard{ this };
        struct Prepared {
            ID3D12PipelineState* pso = nullptr; // AddRef rilasciato a fine submit
            const State* st = nullptr;
            uint32_t texSlotByMap[8] = {};
            uint32_t indSlotByStage[4] = {};
            uint32_t sampByMap[8] = {};
            uint32_t sampByInd[4] = {};
            GxConstants cb = {};
        };
        struct PsoGuard {
            std::vector<Prepared>* prep;
            ~PsoGuard() { for (auto& p : *prep) if (p.pso) p.pso->Release(); }
        };
        std::vector<Prepared> prep(stateCount);
        PsoGuard psoGuard{ &prep };
        for (size_t si = 0; si < stateCount; ++si) {
            Prepared& p = prep[si];
            p.st = &states[si];
            p.pso = GetPso(states[si]);
            if (!p.pso) return fallback("PSO non disponibile");
            p.pso->AddRef();
            for (int m = 0; m < 8; ++m) { p.texSlotByMap[m] = whiteTex.srvSlot; p.sampByMap[m] = GetSamplerSlot(states[si].textureFilterEnabled, states[si].textures[m]); }
            const uint8_t nStages = std::min<uint8_t>(states[si].activeTevStages, 16);
            for (uint8_t s = 0; s < nStages; ++s) {
                const auto& ts = states[si].tevStages[s];
                if (states[si].stageReadsTex[s] && states[si].stageTex[s]) {
                    p.texSlotByMap[ts.texMap & 7u] = GetGpuTexture(states[si].stageTex[s])->srvSlot;
                }
            }
            for (int b = 0; b < 4; ++b) {
                p.indSlotByStage[b] = states[si].indTex[b] ? GetGpuTexture(states[si].indTex[b])->srvSlot : whiteTex.srvSlot;
                const uint8_t im = (uint8_t)(states[si].indStages[b].texMap & 7u);
                p.sampByInd[b] = GetSamplerSlot(states[si].textureFilterEnabled, states[si].textures[im]);
            }
            FillConstants(states[si], efbW, efbH, p.cb);
        }
        // Wrap del buffer costanti solo qui, prima di registrare qualsiasi comando.
        if (cbOffset + runCount * cbBytesRun > cbCap) { WaitIdle(); cbOffset = 0; }
        // Conversione vertici -> buffer GPU (clip = NDC * w, w = 1/invW).
        const size_t vertCount = count * 3;
        uint8_t* vbDst = EnsureVertexBuffer(vertCount);
        if (!vbDst) return fallback("vertex buffer");
        for (size_t i = 0; i < count; ++i) {
            for (int k = 0; k < 3; ++k) {
                const GXCommandProcessor::GxHwVertex& tv = tris[i].v[k];
                GpuVertex& gv = reinterpret_cast<GpuVertex*>(vbDst)[i * 3 + k];
                float w = (std::isfinite(tv.invW) && tv.invW != 0.0f) ? (1.0f / tv.invW) : 1.0f;
                const float ndcX = (efbW > 0) ? (tv.sx / (0.5f * (float)efbW) - 1.0f) : 0.0f;
                const float ndcY = (efbH > 0) ? (1.0f - tv.sy / (0.5f * (float)efbH)) : 0.0f;
                float depth = tv.sz / 16777215.0f;
                depth = std::clamp(depth, 0.0f, 1.0f);
                gv.pos[0] = ndcX * w; gv.pos[1] = ndcY * w; gv.pos[2] = depth * w; gv.pos[3] = w;
                for (int c = 0; c < 4; ++c) {
                    gv.col0[c] = tv.c0[c] * (1.0f / 255.0f);
                    gv.col1[c] = tv.c1[c] * (1.0f / 255.0f);
                }
                for (int t = 0; t < 8; ++t) { gv.uv[t][0] = tv.u[t]; gv.uv[t][1] = tv.v[t]; }
            }
        }

        // Registrazione comandi (nessuna esecuzione finche' tutto e' pronto).
        if (FAILED(alloc->Reset()) || FAILED(list->Reset(alloc, prep[0].pso))) return fallback("Reset lista comandi");
        Transition(efbColorRes, efbColorState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Transition(efbDepthRes, efbDepthState, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list->OMSetRenderTargets(1, &rtvCpu, FALSE, &dsvCpu);
        D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)efbW, (float)efbH, 0.0f, 1.0f };
        list->RSSetViewports(1, &vp);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_VERTEX_BUFFER_VIEW vbv = { vbRes->GetGPUVirtualAddress(), (UINT)(vertCount * kVertexStride), kVertexStride };
        list->IASetVertexBuffers(0, 1, &vbv);
        list->SetGraphicsRootSignature(rootSig);
        ID3D12DescriptorHeap* heaps[] = { srvHeap, sampHeap };
        list->SetDescriptorHeaps(2, heaps);
        auto srvBase = srvHeap->GetCPUDescriptorHandleForHeapStart();
        auto sampBase = sampHeap->GetCPUDescriptorHandleForHeapStart();
        auto srvGpu = srvHeap->GetGPUDescriptorHandleForHeapStart();
        auto sampGpu = sampHeap->GetGPUDescriptorHandleForHeapStart();

        size_t segIdx = 0;
        size_t i = 0;
        while (i < count) {
            size_t j = i + 1;
            while (j < count && tris[j].stateIdx == tris[i].stateIdx) ++j;
            Prepared& p = prep[tris[i].stateIdx];
            // Finestra descrittori dedicata a questo segmento (mai condivisa nella lista).
            const uint32_t segBase = (uint32_t)(segIdx * kSegSlots);
            ++segIdx;
            for (int m = 0; m < 8; ++m) {
                CopySrv(srvBase, segBase + (uint32_t)m, p.texSlotByMap[m]);
                CopySamp(sampBase, segBase + (uint32_t)m, p.sampByMap[m]);
            }
            for (int b = 0; b < 4; ++b) {
                CopySrv(srvBase, segBase + (uint32_t)(8 + b), p.indSlotByStage[b]);
                CopySamp(sampBase, segBase + (uint32_t)(8 + b), p.sampByInd[b]);
            }
            D3D12_GPU_DESCRIPTOR_HANDLE segSrvGpu = srvGpu;
            segSrvGpu.ptr += (UINT64)segBase * srvDescSize;
            D3D12_GPU_DESCRIPTOR_HANDLE segSampGpu = sampGpu;
            segSampGpu.ptr += (UINT64)segBase * sampDescSize;
            list->SetGraphicsRootDescriptorTable(0, segSrvGpu);
            list->SetGraphicsRootDescriptorTable(1, segSampGpu);
            // Costanti da buffer circolare (offset gia' sistemato a inizio submit).
            const size_t cbBytes = cbBytesRun;
            std::memcpy(cbMapped + cbOffset, &p.cb, sizeof(GxConstants));
            list->SetGraphicsRootConstantBufferView(2, cbRes->GetGPUVirtualAddress() + cbOffset);
            cbOffset += cbBytes;
            list->SetPipelineState(p.pso);
            // Scissor GX (coordinate incluse) -> rect D3D12 (right/bottom esclusi).
            const State& st = *p.st;
            LONG sx0 = std::max<LONG>(0, st.scissorX0);
            LONG sy0 = std::max<LONG>(0, st.scissorY0);
            LONG sx1 = std::min<LONG>((LONG)efbW, (LONG)st.scissorX1 + 1);
            LONG sy1 = std::min<LONG>((LONG)efbH, (LONG)st.scissorY1 + 1);
            if (sx0 < sx1 && sy0 < sy1) {
                D3D12_RECT sr = { sx0, sy0, sx1, sy1 };
                list->RSSetScissorRects(1, &sr);
                list->DrawInstanced((UINT)((j - i) * 3), 1, (UINT)(i * 3), 0);
            }
            i = j;
        }
        if (!ExecuteAndWait()) return fallback("esecuzione submit");
        efbColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        efbDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        stats.submits++;
        stats.tris += count;
        if (stats.submits <= 3 || (stats.submits % 300) == 0) {
            char buf[256];
            std::snprintf(buf, sizeof(buf), "[GX-D3D12] submit #%llu tris=%llu pso=%llu tex=%llu fallback=%llu readback=%llu clears=%llu uploads=%llu",
                          (unsigned long long)stats.submits, (unsigned long long)stats.tris,
                          (unsigned long long)stats.psoCreated, (unsigned long long)stats.texCreated,
                          (unsigned long long)stats.fallbacks, (unsigned long long)stats.readbacks,
                          (unsigned long long)stats.clears, (unsigned long long)stats.uploads);
            LogMsg(buf);
        }
        return true;
    }

    bool ReadbackEfb(std::vector<uint32_t>& color, std::vector<uint32_t>& depth,
                     uint32_t efbW, uint32_t efbH) override {
        std::lock_guard<std::mutex> lock(backendMtx);
        if (!ready) return false;
        if (efbW == 0 || efbH == 0 || efbW > kMaxEfbW || efbH > kMaxEfbH) return false;
        const UINT pitchC = Align512(efbW * 4u);
        const UINT pitchD = Align512(efbW * 4u);
        if (!EnsureReadbackBuffer(&rbColor, rbColorCap, (size_t)pitchC * efbH)) return false;
        if (!EnsureReadbackBuffer(&rbDepth, rbDepthCap, (size_t)pitchD * efbH)) return false;
        if (FAILED(alloc->Reset()) || FAILED(list->Reset(alloc, nullptr))) return false;
        Transition(efbColorRes, efbColorState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(efbDepthRes, efbDepthState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        CopyRegion(efbColorRes, rbColor, DXGI_FORMAT_R8G8B8A8_UNORM, efbW, efbH, pitchC);
        CopyRegion(efbDepthRes, rbDepth, DXGI_FORMAT_D32_FLOAT, efbW, efbH, pitchD);
        Transition(efbColorRes, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Transition(efbDepthRes, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        if (!ExecuteAndWait()) return false;
        efbColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        efbDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        color.resize((size_t)efbW * efbH);
        depth.resize((size_t)efbW * efbH);
        const uint8_t* pc = nullptr;
        const uint8_t* pd = nullptr;
        D3D12_RANGE rg = { 0, 0 };
        if (FAILED(rbColor->Map(0, &rg, const_cast<void**>(reinterpret_cast<const void**>(&pc))))) return false;
        if (FAILED(rbDepth->Map(0, &rg, const_cast<void**>(reinterpret_cast<const void**>(&pd))))) { rbColor->Unmap(0, nullptr); return false; }
        for (uint32_t y = 0; y < efbH; ++y) {
            std::memcpy(&color[(size_t)y * efbW], pc + (size_t)y * pitchC, (size_t)efbW * 4u);
            const float* drow = reinterpret_cast<const float*>(pd + (size_t)y * pitchD);
            uint32_t* ddst = &depth[(size_t)y * efbW];
            for (uint32_t x = 0; x < efbW; ++x) {
                float z = drow[x];
                if (!(z > 0.0f)) ddst[x] = 0;
                else if (z >= 1.0f) ddst[x] = 0x00FFFFFFu;
                else ddst[x] = (uint32_t)(z * 16777215.0f + 0.5f);
            }
        }
        rbColor->Unmap(0, nullptr);
        rbDepth->Unmap(0, nullptr);
        stats.readbacks++;
        return true;
    }

    bool UploadEfb(const uint32_t* color, const uint32_t* depth24,
                   uint32_t efbW, uint32_t efbH) override {
        std::lock_guard<std::mutex> lock(backendMtx);
        if (!ready || !color || !depth24) return false;
        if (efbW == 0 || efbH == 0 || efbW > kMaxEfbW || efbH > kMaxEfbH) return false;
        const UINT pitchC = Align512(efbW * 4u);
        const UINT pitchD = Align512(efbW * 4u);
        uint8_t* upC = nullptr;
        uint8_t* upD = nullptr;
        if (!EnsureUploadBuffer(&upColor, upColorCap, (size_t)pitchC * efbH, &upC)) return false;
        if (!EnsureUploadBuffer(&upDepth, upDepthCap, (size_t)pitchD * efbH, &upD)) return false;
        for (uint32_t y = 0; y < efbH; ++y) {
            std::memcpy(upC + (size_t)y * pitchC, &color[(size_t)y * efbW], (size_t)efbW * 4u);
            float* drow = reinterpret_cast<float*>(upD + (size_t)y * pitchD);
            const uint32_t* dsrc = &depth24[(size_t)y * efbW];
            for (uint32_t x = 0; x < efbW; ++x) drow[x] = (float)(dsrc[x] & 0x00FFFFFFu) * (1.0f / 16777215.0f);
        }
        upColor->Unmap(0, nullptr);
        upDepth->Unmap(0, nullptr);
        if (FAILED(alloc->Reset()) || FAILED(list->Reset(alloc, nullptr))) return false;
        Transition(efbColorRes, efbColorState, D3D12_RESOURCE_STATE_COPY_DEST);
        Transition(efbDepthRes, efbDepthState, D3D12_RESOURCE_STATE_COPY_DEST);
        CopyRegion(upColor, efbColorRes, DXGI_FORMAT_R8G8B8A8_UNORM, efbW, efbH, pitchC, true);
        CopyRegion(upDepth, efbDepthRes, DXGI_FORMAT_D32_FLOAT, efbW, efbH, pitchD, true);
        Transition(efbColorRes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Transition(efbDepthRes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        if (!ExecuteAndWait()) return false;
        efbColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        efbDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        stats.uploads++;
        return true;
    }

    bool ClearEfb(uint32_t rgba, uint32_t z24, uint32_t efbW, uint32_t efbH) override {
        (void)efbW; (void)efbH;
        std::lock_guard<std::mutex> lock(backendMtx);
        if (!ready) return false;
        HRESULT hrR = alloc->Reset();
        if (FAILED(hrR)) { char b[128]; std::snprintf(b, sizeof(b), "[GX-D3D12] Clear: allocator Reset fallita (0x%08lX)", (unsigned long)hrR); LogMsg(b); return false; }
        hrR = list->Reset(alloc, nullptr);
        if (FAILED(hrR)) { char b[128]; std::snprintf(b, sizeof(b), "[GX-D3D12] Clear: list Reset fallita (0x%08lX)", (unsigned long)hrR); LogMsg(b); return false; }
        Transition(efbColorRes, efbColorState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Transition(efbDepthRes, efbDepthState, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        const float cc[4] = { (float)(rgba & 0xFFu) / 255.0f, (float)((rgba >> 8) & 0xFFu) / 255.0f,
                              (float)((rgba >> 16) & 0xFFu) / 255.0f, (float)((rgba >> 24) & 0xFFu) / 255.0f };
        list->ClearRenderTargetView(rtvCpu, cc, 0, nullptr);
        float zf = std::clamp((float)(z24 & 0x00FFFFFFu) * (1.0f / 16777215.0f), 0.0f, 1.0f);
        list->ClearDepthStencilView(dsvCpu, D3D12_CLEAR_FLAG_DEPTH, zf, 0, 0, nullptr);
        if (!ExecuteAndWait()) return false;
        efbColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        efbDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        stats.clears++;
        return true;
    }

private:
    static constexpr uint32_t kMaxEfbW = GXCommandProcessor::EFB_MAX_W * GXCommandProcessor::MAX_INTERNAL_SCALE;
    static constexpr uint32_t kMaxEfbH = GXCommandProcessor::EFB_MAX_H * GXCommandProcessor::MAX_INTERNAL_SCALE;
    static constexpr UINT kVertexStride = sizeof(float) * (4 + 4 + 4 + 16);
    // Slot descrittore per segmento di stato (8 tex + 4 ind, con margine): ogni
    // segmento copia i suoi descrittori nella propria finestra, perche' la GPU
    // legge gli heap solo all'esecuzione della lista (copie dei segmenti
    // precedenti nella stessa lista su slot condivisi verrebbero sovrascritte).
    static constexpr UINT kSegSlots = 16;
    static constexpr UINT kMaxSegPerSubmit = 128;
    static constexpr UINT kDrawReserve = kSegSlots * kMaxSegPerSubmit; // 2048 slot in testa agli heap
    static constexpr UINT kSrvHeapCount = 8192;
    static constexpr UINT kSampHeapCount = 4096;

    struct GpuVertex {
        float pos[4];
        float col0[4];
        float col1[4];
        float uv[8][2];
    };
    static_assert(sizeof(GpuVertex) == kVertexStride, "GpuVertex stride mismatch");

    // Layout C++ del cbuffer GxConst (deve combaciare con l'HLSL generato).
    struct GxConstants {
        float tevReg[4][4];
        float konstArr[16][4];
        float fogColorA[4];
        float fogParamsA[4];
        float fogRangeKArr[12];
        float fogMiscA[4];
        float fogRangeA[4];
        float alphaTestA[4];
        float alphaMiscA[4];
    };
    static_assert(sizeof(GxConstants) == (16 + 64 + 4 + 4 + 12 + 4 + 4 + 4 + 4) * sizeof(float), "GxConstants layout");

    struct GpuTex {
        ID3D12Resource* res = nullptr;
        uint32_t srvSlot = 0xFFFFFFFFu;
        uint32_t addr = 0, width = 0, height = 0, mipLevels = 0;
        uint32_t sig0 = 0, sigMid = 0, sigEnd = 0;
        uint64_t tlutSig = 0;
    };

    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE fenceEvent = nullptr;
    UINT64 fenceValue = 0;
    ID3D12DescriptorHeap* srvHeap = nullptr;
    ID3D12DescriptorHeap* sampHeap = nullptr;
    ID3D12DescriptorHeap* rtvHeap = nullptr;
    ID3D12DescriptorHeap* dsvHeap = nullptr;
    ID3D12RootSignature* rootSig = nullptr;
    ID3D12Resource* efbColorRes = nullptr;
    ID3D12Resource* efbDepthRes = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE dsvCpu = {};
    D3D12_RESOURCE_STATES efbColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_RESOURCE_STATES efbDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    UINT srvDescSize = 0, sampDescSize = 0;
    bool ready = false;
    bool inSubmit = false; // durante un submit le cache non vengono svuotate (slot gia' preparati)
    std::mutex backendMtx;

    GpuTex whiteTex;
    std::unordered_map<const CxTex*, GpuTex> texByPtr;
    uint32_t nextSrvSlot = kDrawReserve; // zona dedicata dopo la finestra di disegno per-segmento
    std::unordered_map<uint64_t, uint32_t> sampSlots;
    uint32_t nextSampSlot = kDrawReserve;
    std::unordered_map<std::string, ID3D12PipelineState*> psoCache;

    ID3D12Resource* vbRes = nullptr;
    uint8_t* vbMapped = nullptr;
    size_t vbCapVerts = 0;
    ID3D12Resource* cbRes = nullptr;
    uint8_t* cbMapped = nullptr;
    size_t cbCap = 0, cbOffset = 0;
    ID3D12Resource* rbColor = nullptr;
    ID3D12Resource* rbDepth = nullptr;
    size_t rbColorCap = 0, rbDepthCap = 0;
    ID3D12Resource* upColor = nullptr;
    ID3D12Resource* upDepth = nullptr;
    size_t upColorCap = 0, upDepthCap = 0;

    void LogMsg(const std::string& m) { if (logFn) logFn(m.c_str()); }
    static UINT Align512(UINT v) { return (v + 511u) & ~511u; }
    static UINT Align256(UINT v) { return (v + 255u) & ~255u; }

    bool WaitIdle() {
        if (!queue || !fence) return false;
        const UINT64 v = ++fenceValue;
        if (FAILED(queue->Signal(fence, v))) return false;
        fence->SetEventOnCompletion(v, fenceEvent);
        return WaitForSingleObject(fenceEvent, INFINITE) == WAIT_OBJECT_0;
    }
    bool ExecuteAndWait() {
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = { list };
        queue->ExecuteCommandLists(1, lists);
        return WaitIdle();
    }
    void Transition(ID3D12Resource* res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (!res || from == to) return;
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = res;
        b.Transition.StateBefore = from;
        b.Transition.StateAfter = to;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    // Copia una regione 2D w*h tra texture e buffer placed (pitch allineato 512).
    void CopyRegion(ID3D12Resource* srcRes, ID3D12Resource* dstRes, DXGI_FORMAT fmt,
                    uint32_t w, uint32_t h, UINT pitch, bool srcIsBuffer = false) {
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        D3D12_TEXTURE_COPY_LOCATION src = {};
        if (srcIsBuffer) {
            src.pResource = srcRes;
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint.Offset = 0;
            src.PlacedFootprint.Footprint.Format = fmt;
            src.PlacedFootprint.Footprint.Width = w;
            src.PlacedFootprint.Footprint.Height = h;
            src.PlacedFootprint.Footprint.Depth = 1;
            src.PlacedFootprint.Footprint.RowPitch = pitch;
            dst.pResource = dstRes;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.SubresourceIndex = 0;
            D3D12_BOX box = { 0, 0, 0, w, h, 1 };
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        } else {
            src.pResource = srcRes;
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex = 0;
            dst.pResource = dstRes;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint.Offset = 0;
            dst.PlacedFootprint.Footprint.Format = fmt;
            dst.PlacedFootprint.Footprint.Width = w;
            dst.PlacedFootprint.Footprint.Height = h;
            dst.PlacedFootprint.Footprint.Depth = 1;
            dst.PlacedFootprint.Footprint.RowPitch = pitch;
            D3D12_BOX box = { 0, 0, 0, w, h, 1 };
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        }
    }

    bool CreateUploadBuffer(size_t bytes, ID3D12Resource** out, uint8_t** outMapped, bool keepMapped) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = (UINT64)std::max<size_t>(bytes, 1);
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource* res = nullptr;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&res)))) return false;
        *out = res;
        if (keepMapped) {
            D3D12_RANGE rg = { 0, 0 };
            void* p = nullptr;
            if (FAILED(res->Map(0, &rg, &p))) return false;
            *outMapped = static_cast<uint8_t*>(p);
        }
        return true;
    }
    bool EnsureUploadBuffer(ID3D12Resource** slot, size_t& cap, size_t bytes, uint8_t** mapped) {
        if (*slot && cap >= bytes) {
            D3D12_RANGE rg = { 0, 0 };
            return SUCCEEDED((*slot)->Map(0, &rg, reinterpret_cast<void**>(mapped)));
        }
        WaitIdle();
        if (*slot) { (*slot)->Release(); *slot = nullptr; }
        if (!CreateUploadBuffer(bytes, slot, mapped, false)) return false;
        cap = bytes;
        D3D12_RANGE rg = { 0, 0 };
        return SUCCEEDED((*slot)->Map(0, &rg, reinterpret_cast<void**>(mapped)));
    }
    bool EnsureReadbackBuffer(ID3D12Resource** slot, size_t& cap, size_t bytes) {
        if (*slot && cap >= bytes) return true;
        WaitIdle();
        if (*slot) { (*slot)->Release(); *slot = nullptr; }
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = (UINT64)bytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(slot)))) return false;
        cap = bytes;
        return true;
    }
    uint8_t* EnsureVertexBuffer(size_t verts) {
        if (vbRes && vbCapVerts >= verts && vbMapped) return vbMapped;
        WaitIdle();
        if (vbRes) { vbRes->Unmap(0, nullptr); vbRes->Release(); vbRes = nullptr; vbMapped = nullptr; }
        size_t cap = 65536;
        while (cap < verts) cap *= 2;
        if (!CreateUploadBuffer(cap * kVertexStride, &vbRes, &vbMapped, true)) return nullptr;
        vbCapVerts = cap;
        return vbMapped;
    }

    bool CreateRootSignature() {
        D3D12_DESCRIPTOR_RANGE srvs = {};
        srvs.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvs.NumDescriptors = 16;
        srvs.BaseShaderRegister = 0;
        srvs.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        D3D12_DESCRIPTOR_RANGE samps = {};
        samps.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        samps.NumDescriptors = 16;
        samps.BaseShaderRegister = 0;
        samps.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable.NumDescriptorRanges = 1;
        params[0].DescriptorTable.pDescriptorRanges = &srvs;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &samps;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[2].Descriptor.ShaderRegister = 0;
        params[2].Descriptor.RegisterSpace = 0;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC desc = {};
        desc.NumParameters = 3;
        desc.pParameters = params;
        desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ID3DBlob* sig = nullptr;
        ID3DBlob* err = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) {
            if (err) { LogMsg("[GX-D3D12] Serializzazione root signature fallita: " + std::string((char*)err->GetBufferPointer())); err->Release(); }
            return false;
        }
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig));
        sig->Release();
        return SUCCEEDED(hr);
    }

    bool CreateEfbResources() {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC cd = {};
        cd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        cd.Width = kMaxEfbW;
        cd.Height = kMaxEfbH;
        cd.DepthOrArraySize = 1;
        cd.MipLevels = 1;
        cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        cd.SampleDesc.Count = 1;
        cd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        cd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        HRESULT hrC = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &cd, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&efbColorRes));
        if (FAILED(hrC)) { char b[128]; std::snprintf(b, sizeof(b), "[GX-D3D12] EFB colore fallita (0x%08lX)", (unsigned long)hrC); LogMsg(b); return false; }
        D3D12_RESOURCE_DESC dd = cd;
        dd.Format = DXGI_FORMAT_R32_TYPELESS;
        dd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        HRESULT hrD = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &dd, D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&efbDepthRes));
        if (FAILED(hrD)) { char b[128]; std::snprintf(b, sizeof(b), "[GX-D3D12] EFB depth fallita (0x%08lX)", (unsigned long)hrD); LogMsg(b); return false; }
        rtvCpu = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(efbColorRes, nullptr, rtvCpu);
        dsvCpu = dsvHeap->GetCPUDescriptorHandleForHeapStart();
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv = {};
        dsv.Format = DXGI_FORMAT_D32_FLOAT;
        dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(efbDepthRes, &dsv, dsvCpu);
        efbColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        efbDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        // Clear iniziale: nero opaco + depth al massimo (come gli array CPU).
        return ClearEfb(0xFF000000u, 0x00FFFFFFu, kMaxEfbW, kMaxEfbH);
    }

    void CopySrv(D3D12_CPU_DESCRIPTOR_HANDLE base, uint32_t dstSlot, uint32_t srcSlot) {
        D3D12_CPU_DESCRIPTOR_HANDLE dst = base;
        dst.ptr += (size_t)dstSlot * srvDescSize;
        D3D12_CPU_DESCRIPTOR_HANDLE src = srvHeap->GetCPUDescriptorHandleForHeapStart();
        src.ptr += (size_t)srcSlot * srvDescSize;
        device->CopyDescriptorsSimple(1, dst, src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    void CopySamp(D3D12_CPU_DESCRIPTOR_HANDLE base, uint32_t dstSlot, uint32_t srcSlot) {
        D3D12_CPU_DESCRIPTOR_HANDLE dst = base;
        dst.ptr += (size_t)dstSlot * sampDescSize;
        D3D12_CPU_DESCRIPTOR_HANDLE src = sampHeap->GetCPUDescriptorHandleForHeapStart();
        src.ptr += (size_t)srcSlot * sampDescSize;
        device->CopyDescriptorsSimple(1, dst, src, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    }

    void ClearTextureCache() {
        WaitIdle();
        for (auto& kv : texByPtr) if (kv.second.res) { kv.second.res->Release(); kv.second.res = nullptr; }
        texByPtr.clear();
        nextSrvSlot = kDrawReserve + 1; // slot kDrawReserve resta la texture bianca
    }

    bool CreateGpuTexture(const CxTex* tex, GpuTex& out) {
        const uint32_t w = std::max<uint32_t>(1, tex->width);
        const uint32_t h = std::max<uint32_t>(1, tex->height);
        const uint32_t levels = 1u + (uint32_t)tex->mips.size();
        if (nextSrvSlot >= kSrvHeapCount) {
            if (inSubmit) return false; // slot esauriti a meta' submit: il chiamante usa la bianca
            ClearTextureCache();
        }
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = w;
        rd.Height = h;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = (UINT16)levels;
        rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        ID3D12Resource* res = nullptr;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&res)))) return false;

        // Upload di tutta la catena: livello 0 = rgba, 1..N = mips (gia' decodificati su CPU).
        UINT64 total = 0;
        std::vector<UINT> pitches(levels, 0);
        std::vector<UINT64> offsets(levels, 0);
        for (uint32_t l = 0; l < levels; ++l) {
            const uint32_t lw = (l == 0) ? w : std::max<uint32_t>(1, tex->mips[l - 1].width);
            pitches[l] = Align512(lw * 4u);
            offsets[l] = total;
            const uint32_t lh = (l == 0) ? h : std::max<uint32_t>(1, tex->mips[l - 1].height);
            total += (UINT64)pitches[l] * lh;
        }
        ID3D12Resource* upload = nullptr;
        uint8_t* up = nullptr;
        if (!CreateUploadBuffer((size_t)total, &upload, &up, false)) { res->Release(); return false; }
        D3D12_RANGE rg = { 0, total };
        if (FAILED(upload->Map(0, &rg, reinterpret_cast<void**>(&up)))) { upload->Release(); res->Release(); return false; }
        for (uint32_t l = 0; l < levels; ++l) {
            const uint32_t lw = (l == 0) ? w : std::max<uint32_t>(1, tex->mips[l - 1].width);
            const uint32_t lh = (l == 0) ? h : std::max<uint32_t>(1, tex->mips[l - 1].height);
            const uint32_t* src = (l == 0) ? tex->rgba.data() : tex->mips[l - 1].rgba.data();
            uint8_t* dst = up + offsets[l];
            for (uint32_t y = 0; y < lh; ++y) {
                if (src && (size_t)y * lw + lw <= ((l == 0) ? tex->rgba.size() : tex->mips[l - 1].rgba.size()))
                    std::memcpy(dst + (size_t)y * pitches[l], src + (size_t)y * lw, (size_t)lw * 4u);
            }
        }
        upload->Unmap(0, nullptr);
        if (FAILED(alloc->Reset()) || FAILED(list->Reset(alloc, nullptr))) { upload->Release(); res->Release(); return false; }
        for (uint32_t l = 0; l < levels; ++l) {
            const uint32_t lw = (l == 0) ? w : std::max<uint32_t>(1, tex->mips[l - 1].width);
            const uint32_t lh = (l == 0) ? h : std::max<uint32_t>(1, tex->mips[l - 1].height);
            D3D12_TEXTURE_COPY_LOCATION dst = {};
            dst.pResource = res;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.SubresourceIndex = l;
            D3D12_TEXTURE_COPY_LOCATION src = {};
            src.pResource = upload;
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint.Offset = offsets[l];
            src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            src.PlacedFootprint.Footprint.Width = lw;
            src.PlacedFootprint.Footprint.Height = lh;
            src.PlacedFootprint.Footprint.Depth = 1;
            src.PlacedFootprint.Footprint.RowPitch = pitches[l];
            D3D12_BOX box = { 0, 0, 0, lw, lh, 1 };
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        }
        Transition(res, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const bool ok = ExecuteAndWait();
        upload->Release();
        if (!ok) { res->Release(); return false; }

        out.res = res;
        out.width = w; out.height = h; out.mipLevels = levels; out.addr = tex->addr;
        out.sig0 = tex->sig0; out.sigMid = tex->sigMid; out.sigEnd = tex->sigEnd; out.tlutSig = tex->tlutSig;
        out.srvSlot = nextSrvSlot++;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = levels;
        D3D12_CPU_DESCRIPTOR_HANDLE slot = srvHeap->GetCPUDescriptorHandleForHeapStart();
        slot.ptr += (size_t)out.srvSlot * srvDescSize;
        device->CreateShaderResourceView(res, &srv, slot);
        stats.texCreated++;
        return true;
    }

    bool CreateWhiteTexture() {
        CxTex tmp;
        tmp.width = 1; tmp.height = 1;
        tmp.rgba.assign(1, 0xFFFFFFFFu);
        tmp.sig0 = tmp.sigMid = tmp.sigEnd = 0xFFFFFFFFu;
        if (!CreateGpuTexture(&tmp, whiteTex)) return false;
        // Lo slot assegnato da CreateGpuTexture e' il primo della zona dedicata
        // (kDrawReserve): resta la texture bianca permanente del backend.
        return true;
    }

    const GpuTex* GetGpuTexture(const CxTex* tex) {
        if (!tex) return &whiteTex;
        auto it = texByPtr.find(tex);
        if (it != texByPtr.end()) {
            const GpuTex& g = it->second;
            if (g.sig0 == tex->sig0 && g.sigMid == tex->sigMid && g.sigEnd == tex->sigEnd &&
                g.tlutSig == tex->tlutSig && g.addr == tex->addr &&
                g.width == tex->width && g.height == tex->height &&
                g.mipLevels == 1u + (uint32_t)tex->mips.size() && g.res) {
                return &g;
            }
            if (g.res) g.res->Release();
            texByPtr.erase(it);
        }
        if (texByPtr.size() > 512 && !inSubmit) ClearTextureCache();
        GpuTex g;
        if (!CreateGpuTexture(tex, g)) {
            LogMsg("[GX-D3D12] Upload texture fallito: uso texture bianca");
            return &whiteTex;
        }
        auto res = texByPtr.emplace(tex, g);
        return &res.first->second;
    }

    static D3D12_SAMPLER_DESC MakeSamplerDesc(bool filterEnabled, const GXTextureState& tx) {
        D3D12_SAMPLER_DESC d = {};
        d.Filter = SamplerFilter(filterEnabled, tx);
        auto addr = [](uint32_t w) {
            switch (w & 3u) {
                case 1: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                case 2: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
                default: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP; // 0 e 3 (quirk hardware: 3 = clamp)
            }
        };
        d.AddressU = addr(tx.wrapS);
        d.AddressV = addr(tx.wrapT);
        d.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        // lodBias e' s2.5 grezzo; la CPU somma (bias>>1) in unita' s28.4 -> /16 in LOD float.
        d.MipLODBias = filterEnabled ? (float)(((int32_t)tx.lodBias >> 1) / 16.0) : 0.0f;
        d.MaxAnisotropy = 1;
        d.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        d.MinLOD = filterEnabled ? (float)tx.minLod / 16.0f : 0.0f;
        d.MaxLOD = (filterEnabled && tx.mipmapFilter != 0) ? (float)tx.maxLod / 16.0f : 0.0f;
        return d;
    }
    uint32_t GetSamplerSlot(bool filterEnabled, const GXTextureState& tx) {
        auto keyOf = [&](const D3D12_SAMPLER_DESC& d) {
            uint64_t k = 0;
            k |= (uint64_t)(uint32_t)d.Filter;
            k |= (uint64_t)(uint32_t)d.AddressU << 8;
            k |= (uint64_t)(uint32_t)d.AddressV << 16;
            k |= (uint64_t)(uint32_t)(d.MipLODBias * 1024.0f + 32768.0f) << 24;
            k |= (uint64_t)(uint32_t)(d.MinLOD * 1024.0f) << 42;
            k |= (uint64_t)(uint32_t)(d.MaxLOD * 1024.0f) << 52;
            return k;
        };
        D3D12_SAMPLER_DESC desc = MakeSamplerDesc(filterEnabled, tx);
        const uint64_t key = keyOf(desc);
        auto it = sampSlots.find(key);
        if (it != sampSlots.end()) return it->second;
        if (nextSampSlot >= kSampHeapCount) { sampSlots.clear(); nextSampSlot = kDrawReserve; }
        const uint32_t slot = nextSampSlot++;
        D3D12_CPU_DESCRIPTOR_HANDLE h = sampHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (size_t)slot * sampDescSize;
        device->CreateSampler(&desc, h);
        sampSlots[key] = slot;
        return slot;
    }

    static void FillConstants(const State& st, uint32_t efbW, uint32_t efbH, uint32_t internalScale, GxConstants& c) {
        std::memset(&c, 0, sizeof(c));
        for (int i = 0; i < 4; ++i) for (int k = 0; k < 4; ++k) c.tevReg[i][k] = (float)st.tevReg[i][k];
        for (int s = 0; s < 16; ++s) for (int k = 0; k < 4; ++k) c.konstArr[s][k] = (float)st.konst[s][k];
        c.fogColorA[0] = (float)st.fogColor[0];
        c.fogColorA[1] = (float)st.fogColor[1];
        c.fogColorA[2] = (float)st.fogColor[2];
        c.fogParamsA[0] = st.fogA;
        c.fogParamsA[1] = st.fogC;
        c.fogParamsA[2] = (float)st.fogBMag;
        c.fogParamsA[3] = (float)st.fogBShft;
        for (int i = 0; i < 12; ++i) c.fogRangeKArr[i] = st.fogRangeK[i];
        c.fogMiscA[0] = st.fogProj ? 1.0f : 0.0f;
        c.fogMiscA[1] = (float)st.fogFsel;
        c.fogMiscA[2] = st.fogRangeEnabled ? 1.0f : 0.0f;
        c.fogMiscA[3] = (float)st.efbPixelFormat;
        c.fogRangeA[0] = st.fogRangeCenter;
        c.fogRangeA[1] = st.fogRangeW;
        c.fogRangeA[2] = (float)std::max<uint32_t>(1, internalScale);
        c.fogRangeA[3] = st.ditherEnabled ? 1.0f : 0.0f;
        c.alphaTestA[0] = (float)st.alphaRef0;
        c.alphaTestA[1] = (float)st.alphaRef1;
        c.alphaTestA[2] = (float)st.alphaComp0;
        c.alphaTestA[3] = (float)st.alphaComp1;
        c.alphaMiscA[0] = (float)st.alphaLogic;
        (void)efbW; (void)efbH;
    }
    static void FillConstants(const State& st, uint32_t efbW, uint32_t efbH, GxConstants& c) {
        const uint32_t scale = (efbW > GXCommandProcessor::EFB_MAX_W) ? (efbW / GXCommandProcessor::EFB_MAX_W) : 1;
        FillConstants(st, efbW, efbH, scale, c);
    }

    ID3D12PipelineState* GetPso(const State& st) {
        std::string key = StateKey(st);
        auto it = psoCache.find(key);
        if (it != psoCache.end()) return it->second;
        if (psoCache.size() > 256) {
            WaitIdle();
            for (auto& kv : psoCache) if (kv.second) kv.second->Release();
            psoCache.clear();
        }
        const std::string code = GenerateShader(st);
        if (const char* dumpDir = std::getenv("WII_GX_DUMP_SHADER_DIR")) {
            static int s_dumpN = 0;
            char path[1024];
            std::snprintf(path, sizeof(path), "%s\\gx_pso_%d.hlsl", dumpDir, s_dumpN++);
            FILE* f = std::fopen(path, "wb");
            if (f) { std::fwrite(code.data(), 1, code.size(), f); std::fclose(f); }
        }
        ID3DBlob* vs = nullptr;
        ID3DBlob* ps = nullptr;
        ID3DBlob* err = nullptr;
        HRESULT hr = D3DCompile(code.c_str(), code.size(), nullptr, nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vs, &err);
        if (FAILED(hr)) {
            LogMsg("[GX-D3D12] Compilazione VS fallita" + std::string(err ? (": " + std::string((char*)err->GetBufferPointer())).substr(0, 300) : ""));
            if (err) err->Release();
            if (vs) vs->Release();
            return nullptr;
        }
        hr = D3DCompile(code.c_str(), code.size(), nullptr, nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &ps, &err);
        if (FAILED(hr)) {
            LogMsg("[GX-D3D12] Compilazione PS fallita" + std::string(err ? (": " + std::string((char*)err->GetBufferPointer())).substr(0, 300) : ""));
            if (err) err->Release();
            if (vs) vs->Release();
            if (ps) ps->Release();
            return nullptr;
        }
        if (err) err->Release();

        static const D3D12_INPUT_ELEMENT_DESC kLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 56, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 64, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 72, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 4, DXGI_FORMAT_R32G32_FLOAT, 0, 80, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 5, DXGI_FORMAT_R32G32_FLOAT, 0, 88, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 6, DXGI_FORMAT_R32G32_FLOAT, 0, 96, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 7, DXGI_FORMAT_R32G32_FLOAT, 0, 104, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootSig;
        pd.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
        pd.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
        pd.BlendState.AlphaToCoverageEnable = FALSE;
        pd.BlendState.IndependentBlendEnable = FALSE;
        D3D12_RENDER_TARGET_BLEND_DESC bt = {};
        bt.BlendEnable = st.blendEnable ? TRUE : FALSE;
        bt.LogicOpEnable = FALSE;
        bt.SrcBlend = BlendFactorSrc(st.srcFactor);
        bt.DestBlend = BlendFactorDst(st.dstFactor);
        bt.BlendOp = st.blendSubtract ? D3D12_BLEND_OP_SUBTRACT : D3D12_BLEND_OP_ADD;
        bt.SrcBlendAlpha = D3D12_BLEND_ONE;   // l'alpha GX e' sempre quello sorgente (come nel percorso CPU)
        bt.DestBlendAlpha = D3D12_BLEND_ZERO;
        bt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        const bool writeAlpha = (st.efbPixelFormat == 1) ? st.alphaUpdate : st.colorUpdate;
        bt.RenderTargetWriteMask = (UINT)((st.colorUpdate ? (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE) : 0) |
                                          (writeAlpha ? D3D12_COLOR_WRITE_ENABLE_ALPHA : 0));
        pd.BlendState.RenderTarget[0] = bt;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; // winding gia' cullato dal front-end CPU
        pd.RasterizerState.FrontCounterClockwise = FALSE;
        pd.RasterizerState.DepthBias = 0;
        pd.RasterizerState.DepthBiasClamp = 0.0f;
        pd.RasterizerState.SlopeScaledDepthBias = 0.0f;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.RasterizerState.MultisampleEnable = FALSE;
        pd.RasterizerState.AntialiasedLineEnable = FALSE;
        pd.RasterizerState.ForcedSampleCount = 0;
        pd.DepthStencilState.DepthEnable = st.zEnable ? TRUE : FALSE;
        pd.DepthStencilState.DepthWriteMask = st.zUpdate ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        pd.DepthStencilState.DepthFunc = ZFunc(st.zFunc);
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.DepthStencilState.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
        pd.DepthStencilState.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
        pd.InputLayout = { kLayout, (UINT)(sizeof(kLayout) / sizeof(kLayout[0])) };
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        pd.SampleDesc.Quality = 0;
        ID3D12PipelineState* pso = nullptr;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        vs->Release();
        ps->Release();
        if (FAILED(hr) || !pso) {
            LogMsg("[GX-D3D12] Creazione PSO fallita");
            return nullptr;
        }
        psoCache[std::move(key)] = pso;
        stats.psoCreated++;
        return pso;
    }
};

} // namespace WiiPort
