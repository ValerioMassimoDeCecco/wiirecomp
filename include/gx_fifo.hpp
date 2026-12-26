#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <vector>
#include <array>
#include <unordered_map>
#include <functional>
#include <algorithm>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include "wii_types.hpp"

namespace WiiPort {

enum class GXPrimitive : uint8_t {
    Quads         = 0x80,
    Quads2        = 0x88,
    Triangles     = 0x90,
    TriangleStrip = 0x98,
    TriangleFan   = 0xA0,
    Lines         = 0xA8,
    LineStrip     = 0xB0,
    Points        = 0xB8
};

struct UniversalVertex {
    float x, y, z;
    uint32_t colorRGBA;
    float u, v;
};

struct TEVStage {
    uint8_t colorInA = 15, colorInB = 15, colorInC = 15, colorInD = 15;
    uint8_t colorBias = 0, colorOp = 0, colorClamp = 1, colorScale = 0, colorRegId = 0;

    uint8_t alphaInA = 7, alphaInB = 7, alphaInC = 7, alphaInD = 7;
    uint8_t alphaBias = 0, alphaOp = 0, alphaClamp = 1, alphaScale = 0, alphaRegId = 0;
    uint8_t rswap = 0, tswap = 0;

    uint8_t texMap = 0, texCoord = 0, rasChan = 7;
    bool texEnable = false;

    uint8_t indStage = 0, indFmt = 0, indBias = 0, indAlphaSel = 0;
    uint8_t indMtxSel = 0, indWrapS = 0, indWrapT = 0;
    bool indAddPrev = false, indUtcLod = false;
};

struct IndStageCfg {
    uint8_t texMap = 0, texCoord = 0, scaleS = 0, scaleT = 0;
};

struct IndMtxCfg {
    int16_t m[2][3] = {};
    int32_t scaleExp = 0;
};

struct GXTextureState {
    uint32_t addr = 0;
    uint32_t width = 1, height = 1;
    uint32_t format = 6; // RGBA8
    uint32_t wrapS = 0, wrapT = 0; // 0=clamp, 1=repeat, 2=mirror, 3=clamp (hardware quirk)
    uint8_t  magFilter = 0, minFilter = 0; // TexMode0 bit 4 / bit 7: 0=near, 1=linear
    uint8_t  mipmapFilter = 0; // TexMode0 bits 5..6: 0=none, 1=point, 2=linear
    bool     diagLod = false;  // TexMode0 bit 8: 0=edge, 1=diagonal
    int8_t   lodBias = 0;      // TexMode0 bits 9..16: signed s2.5 LOD bias (raw bits)
    uint8_t  maxAniso = 0;     // TexMode0 bits 19..20 (parsed, filtering stays isotropic)
    bool     lodClamp = false; // TexMode0 bit 21 (parsed; clamp is applied unconditionally)
    uint16_t minLod = 0, maxLod = 0; // TexMode1 s28.4 units (1/16 LOD)
    uint32_t tlutAddr = 0;
    uint32_t tlutFmt = 0;
    uint32_t tmemOffset = 0;
};

struct DecodedGXVertex {
    float pos[3] = {0, 0, 0};
    float nrm[3] = {0, 0, 1};
    uint8_t col[2][4] = {{255, 255, 255, 255}, {255, 255, 255, 255}};
    float tex[8][2] = {};
    uint8_t posMtxIdx = 0;
    uint8_t texMtxIdx[8] = {60, 60, 60, 60, 60, 60, 60, 60};
};

struct RasterVertex {
    float sx, sy, sz, invW;
    uint8_t c[4];
    uint8_t c1[4] = {0, 0, 0, 0};
    float u[8], v[8];
};

/// Processore completo della pipeline GPU Hollywood (GX FIFO, CP, XF, BP, TEV, Texture e copia EFB->XFB).
class GXCommandProcessor {
public:
    static constexpr uint32_t EFB_MAX_W = 720;
    static constexpr uint32_t EFB_MAX_H = 576;
    static constexpr uint32_t MAX_INTERNAL_SCALE = 2; // optional supersampling (1 = console native)

    std::vector<UniversalVertex> vertexOutputBuffer;
    std::vector<uint8_t> fifoStream;
    size_t fifoReadPos = 0;
    size_t fifoPendingNeed = 0;

    TEVStage tevStages[16];
    uint8_t activeTevStages = 1;
    uint8_t numIndStages = 0;
    IndStageCfg indStages[4]{};
    IndMtxCfg indMtx[3]{};
    uint8_t indMtxScaleBits[3]{};
    uint8_t indIMask = 0xFF;
    uint8_t numTexGens = 1;
    uint8_t numColorChans = 1;
    uint8_t cullMode = 0; // 0=none, 1=front, 2=back, 3=all

    // PE / EFB / Copy state
    uint16_t peToken = 0;
    uint16_t peStatus = 0; // bit 2 = token, bit 3 = finish
    uint32_t efbCopySrcX = 0, efbCopySrcY = 0;
    uint32_t efbCopySrcW = 640, efbCopySrcH = 480;
    uint32_t xfbCopyDstAddr = 0;
    uint32_t xfbCopyStrideBytes = 640 * 2;
    uint32_t copyFilterLo = 0x595000, copyFilterHi = 0x15;
    uint8_t  clearColor[4] = {0, 0, 0, 255}; // R, G, B, A
    uint32_t clearZ = 0x00FFFFFF;

    // Blending & Depth & Alpha compare
    bool zEnable = true, zUpdate = true;
    uint8_t zFunc = 3; // LEQUAL
    bool blendEnable = false, colorUpdate = true, alphaUpdate = true;
    uint8_t srcFactor = 4, dstFactor = 5, blendSubtract = 0; // SRC_ALPHA, INV_SRC_ALPHA
    uint8_t alphaComp0 = 7, alphaComp1 = 7, alphaLogic = 0;
    uint8_t alphaRef0 = 0, alphaRef1 = 0;

    // Fog (BP 0xEE..0xF2)
    float    fogA = 0.0f, fogC = 0.0f;
    uint32_t fogBMag = 0, fogBShft = 0;
    bool     fogProj = false; // false=perspective, true=ortho
    uint8_t  fogFsel = 0;     // 0=off, 2=lin, 4=exp, 5=exp2, 6=bexp, 7=bexp2
    uint8_t  fogColor[3] = {0, 0, 0}; // R, G, B
    uint8_t  efbPixelFormat = 1;     // BP 0x43: 0=RGB8, 1=RGBA6, 2=RGB565
    bool     ditherEnabled = false;  // BP 0x41 bit 2 (only meaningful in RGBA6)
    // gx_filter=fast (legacy WII_TEX_FILTER=nearest): ignora i bit di filtro e torna al
    // point sampling, utile per separare un problema di filtro da un problema di contenuto.
    bool     bilinearFilterEnabled = true;
    void SetTextureFilterEnabled(bool enabled) { bilinearFilterEnabled = enabled; }
    // Fog range adjustment (BP 0xE8..0xED)
    int32_t  fogRangeCenterReg = 342;
    bool     fogRangeEnabled = false;
    float    fogRangeK[10] = {};

    // Scissor (offset 342 su Flipper/Hollywood)
    int32_t scissorX0 = 0, scissorY0 = 0, scissorX1 = 639, scissorY1 = 479;

    // CP state
    uint32_t vcdLo[8] = {};
    uint32_t vcdHi[8] = {};
    uint32_t vatA[8] = {};
    uint32_t vatB[8] = {};
    uint32_t vatC[8] = {};
    uint32_t arrayBase[16] = {};
    uint32_t arrayStride[16] = {};
    uint8_t  curPosMtxIdx = 0;
    uint8_t  curTexMtxIdx[8] = {60, 60, 60, 60, 60, 60, 60, 60};

    // XF state
    uint32_t xfMem[0x1000] = {};
    float    vpHalfW = 320.0f, vpHalfH = -240.0f, vpZRange = 16777215.0f;
    float    vpOffX = 342.0f + 320.0f, vpOffY = 342.0f + 240.0f, vpOffZ = 16777215.0f;
    float    projParams[6] = {1.0f / 320.0f, -1.0f, -1.0f / 240.0f, 1.0f, -1.0f, 0.0f};
    uint32_t projType = 1; // 0=persp, 1=ortho
    uint32_t xfAmbColor[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    uint32_t xfMatColor[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    uint32_t xfColorChan[4] = {1, 1, 1, 1}; // default MatSrc=Vertex
    uint32_t xfTexGen[8] = {};

    // TEV registers (0=prev, 1..3=c0..c2) e konst (0..3)
    int32_t tevReg[4][4] = {};
    int32_t tevKonst[4][4] = {};
    uint8_t tevKSel[8] = {};
    uint8_t swapTable[4][4] = {{0,1,2,3}, {0,1,2,3}, {0,1,2,3}, {0,1,2,3}};

    // Textures & TMEM TLUT
    GXTextureState textures[8];
    uint16_t tmemTlut[0x4000] = {}; // 32 KB TLUT palette storage
    struct TlutInfo { uint32_t addr = 0; uint32_t fmt = 0; uint32_t tmem = 0; };
    std::unordered_map<uint32_t, TlutInfo> tmemToTlut;

    // EFB (640x528 logica, RGBA8 + Z24); efbW/efbH crescono con internalScale (SSAA)
    std::vector<uint32_t> efbColor;
    std::vector<uint32_t> efbDepth24;
    uint32_t internalScale = 1;
    uint32_t efbW = EFB_MAX_W, efbH = EFB_MAX_H;

    // Texture decode cache per frame (unique_ptr keeps CachedTexture* stable across inserts)
    struct CachedMipLevel {
        uint32_t width = 0, height = 0;
        uint32_t offset = 0, byteLen = 0; // offset is relative to the base texture address
        uint32_t sig0 = 0, sigMid = 0, sigEnd = 0;
        std::vector<uint32_t> rgba;
    };
    struct CachedTexture {
        uint32_t width = 0, height = 0;
        uint32_t addr = 0, byteLen = 0, sig0 = 0, sigMid = 0, sigEnd = 0;
        uint64_t tlutSig = 0;
        uint8_t tlutFmt = 0;
        uint8_t mipmapFilter = 0; // decode configuration that produced mips[]
        uint16_t minLod = 0, maxLod = 0;
        std::vector<uint32_t> rgba; // level 0
        std::vector<CachedMipLevel> mips; // levels 1..N-1, decoded only when mipmaps are enabled
    };
    std::unordered_map<uint64_t, std::unique_ptr<CachedTexture>> texCache;
    uint32_t tlutEpoch = 1;

    // --- Backend hardware opzionale (Windows: DirectX 12, vedi gx_d3d12_backend.hpp) ---
    // Il front-end GX (FIFO/CP/XF/lighting) resta su CPU come in Dolphin; cambia solo
    // l'esecuzione dei triangoli gia' trasformati: rasterizzazione, TEV, blend/z e
    // alpha-test girano sulla GPU in un render target EFB, con readback su efbColor/
    // efbDepth24 prima di ogni lettura CPU (copie EFB, linee/punti legacy). Se il
    // backend rifiuta un batch (prima di disegnare qualsiasi cosa) si ripiega sul
    // rasterizzatore CPU, che resta il percorso di default e quello di Linux/test.
    struct GxHwVertex {
        float sx = 0.0f, sy = 0.0f, sz = 0.0f, invW = 1.0f;
        uint8_t c0[4] = {255, 255, 255, 255};
        uint8_t c1[4] = {0, 0, 0, 0};
        float u[8] = {};
        float v[8] = {};
    };
    struct GxHwState {
        int32_t scissorX0 = 0, scissorY0 = 0, scissorX1 = 639, scissorY1 = 479;
        uint8_t activeTevStages = 1;
        bool zEnable = true, zUpdate = true;
        uint8_t zFunc = 3;
        bool blendEnable = false, colorUpdate = true, alphaUpdate = true;
        uint8_t efbPixelFormat = 1;
        bool ditherEnabled = false;
        uint8_t srcFactor = 4, dstFactor = 5, blendSubtract = 0;
        uint8_t alphaComp0 = 7, alphaComp1 = 7, alphaLogic = 0, alphaRef0 = 0, alphaRef1 = 0;
        float fogA = 0.0f, fogC = 0.0f;
        uint32_t fogBMag = 0, fogBShft = 0;
        bool fogProj = false;
        uint8_t fogFsel = 0, fogColor[3] = {};
        bool fogRangeEnabled = false;
        float fogRangeCenter = 0.0f, fogRangeW = 1.0f, fogRangeK[12] = {};
        bool textureFilterEnabled = true;
        bool identitySwaps = true, hasIndirect = false, usesRegs123 = false;
        TEVStage tevStages[16];
        int32_t tevReg[4][4] = {};
        int32_t konst[16][4] = {}; // konstResolved per stadio (frazioni/K reg gia' risolte)
        uint8_t swapTable[4][4] = {};
        bool stageReadsTex[16] = {};
        bool stageReadsRas[16] = {};
        GXTextureState textures[8];
        const CachedTexture* stageTex[16] = {};
        uint8_t numIndStages = 0, indIMask = 0xFF;
        IndStageCfg indStages[4]{};
        IndMtxCfg indMtx[3]{};
        const CachedTexture* indTex[4] = {};
    };
    struct GxHwTri {
        GxHwVertex v[3];
        uint32_t stateIdx = 0;
    };
    struct IGxHwBackend {
        virtual ~IGxHwBackend() = default;
        virtual bool IsReady() const = 0;
        // Disegna TUTTI i triangoli o nessuno: false = nessun disegno eseguito (fallback CPU).
        virtual bool SubmitTriangles(const GxHwTri* tris, size_t count,
                                     const GxHwState* states, size_t stateCount,
                                     uint32_t efbW, uint32_t efbH) = 0;
        virtual bool ReadbackEfb(std::vector<uint32_t>& efbColor, std::vector<uint32_t>& efbDepth24,
                                 uint32_t efbW, uint32_t efbH) = 0;
        virtual bool UploadEfb(const uint32_t* efbColor, const uint32_t* efbDepth24,
                               uint32_t efbW, uint32_t efbH) = 0;
        virtual bool ClearEfb(uint32_t rgba, uint32_t z24, uint32_t efbW, uint32_t efbH) = 0;
    };
    IGxHwBackend* hwBackend = nullptr; // non posseduto
    bool hwEnabled = false;
    // Forza il readback GPU->CPU (idempotente): da usare prima di leggere efbColor/efbDepth24.
    bool SyncHwEfbToCpu() { return SyncHwToCpu(); }

    GXCommandProcessor() {
        fifoStream.reserve(1u << 20);
        efbColor.assign(EFB_MAX_W * EFB_MAX_H, 0xFF000000u);
        efbDepth24.assign(EFB_MAX_W * EFB_MAX_H, clearZ);
        ResetState();
        InitWorkers();
    }

    // Optional internal supersampling: 2 = render at 2x and box-downsample on copy.
    // Default 1 keeps native console behavior (and zero cost).
    void SetInternalScale(uint32_t scale) {
        scale = std::clamp<uint32_t>(scale, 1u, MAX_INTERNAL_SCALE);
        if (scale == internalScale) return;
        if (!pendingTris.empty()) FlushRasterBatch();
        internalScale = scale;
        efbW = EFB_MAX_W * scale;
        efbH = EFB_MAX_H * scale;
        efbColor.assign((size_t)efbW * efbH, 0xFF000000u);
        efbDepth24.assign((size_t)efbW * efbH, clearZ);
        texCache.clear();
        stateDirty = true;
        // La dimensione EFB e' cambiata: il render target HW va azzerato alla nuova misura.
        hwGpuDirty = false;
        hwCpuDirty = false;
        if (HwActive() && hwBackend->ClearEfb(0xFF000000u, clearZ, efbW, efbH)) hwGpuDirty = true;
    }
    uint32_t GetInternalScale() const { return internalScale; }

    ~GXCommandProcessor() {
        if (!pendingTris.empty()) FlushRasterBatch();
        {
            std::lock_guard<std::mutex> lk(poolMtx);
            stopWorkers = true;
        }
        poolCvWork.notify_all();
        for (auto& w : workers) {
            if (w.joinable()) w.join();
        }
    }

    void ResetState() {
        if (!pendingTris.empty()) FlushRasterBatch();
        std::memset(tevStages, 0, sizeof(tevStages));
        tevStages[0].colorInA = 15; tevStages[0].colorInB = 15; tevStages[0].colorInC = 15; tevStages[0].colorInD = 10; // RASC
        tevStages[0].colorClamp = 1;
        tevStages[0].alphaInA = 7; tevStages[0].alphaInB = 7; tevStages[0].alphaInC = 7; tevStages[0].alphaInD = 5; // RASA
        tevStages[0].alphaClamp = 1;
        tevStages[0].rasChan = 0;
        activeTevStages = 1;
        numIndStages = 0;
        std::memset(indStages, 0, sizeof(indStages));
        std::memset(indMtx, 0, sizeof(indMtx));
        std::memset(indMtxScaleBits, 0, sizeof(indMtxScaleBits));
        indIMask = 0xFF;
        fogA = fogC = 0.0f;
        fogBMag = fogBShft = 0;
        fogProj = false;
        fogFsel = 0;
        fogColor[0] = fogColor[1] = fogColor[2] = 0;
        fogRangeCenterReg = 342;
        fogRangeEnabled = false;
        std::memset(fogRangeK, 0, sizeof(fogRangeK));
        efbPixelFormat = 1;
        ditherEnabled = false;
        copyFilterLo = 0x595000;
        copyFilterHi = 0x15;
        for (int i = 0; i < 4; ++i) {
            tevReg[i][0] = tevReg[i][1] = tevReg[i][2] = tevReg[i][3] = 255;
            tevKonst[i][0] = tevKonst[i][1] = tevKonst[i][2] = tevKonst[i][3] = 255;
        }
        // Inizializza matrice identita' negli slot principali (0 e 60)
        auto SetIdentity = [&](uint32_t base) {
            if (base + 12 <= 0x1000) {
                std::memset(&xfMem[base], 0, 12 * 4);
                float one = 1.0f;
                uint32_t uOne; std::memcpy(&uOne, &one, 4);
                xfMem[base + 0] = uOne;
                xfMem[base + 5] = uOne;
                xfMem[base + 10] = uOne;
            }
        };
        SetIdentity(0);
        SetIdentity(60 * 4);
        for (int i = 0; i < 8; ++i) {
            curTexMtxIdx[i] = 60;
            xfTexGen[i] = (5 + i) << 7; // GX_TG_TEXi (hardware XF srcRow 5..12)
            vtxFmtCache[i].dirty = true;
        }
        stateDirty = true;
    }

    void BindMemory(uint8_t* m1, size_t m1Sz, uint8_t* m2, size_t m2Sz,
                    std::function<void(uint32_t, const char*)> xfbCb) {
        mem1 = m1; mem1Size = m1Sz;
        mem2 = m2; mem2Size = m2Sz;
        onXfbCopy = std::move(xfbCb);
    }

    std::function<void(const char*)> onDebugLog;
    uint32_t dbgUnknownLogs = 0;

    void PushData(const uint8_t* data, size_t size) {
        if (!data || size == 0) return;
        fifoStream.insert(fifoStream.end(), data, data + size);
        FlushFifo();
    }

    WII_FORCEINLINE void WriteByte(uint8_t byte) {
        fifoStream.push_back(byte);
        FlushFifo();
    }

    WII_FORCEINLINE void WriteHalf(uint16_t half) {
        const size_t n = fifoStream.size();
        fifoStream.resize(n + 2);
        const uint16_t sw = WII_BYTESWAP16(half);
        std::memcpy(fifoStream.data() + n, &sw, 2);
        FlushFifo();
    }

    WII_FORCEINLINE void WriteWord(uint32_t word) {
        const size_t n = fifoStream.size();
        fifoStream.resize(n + 4);
        const uint32_t sw = WII_BYTESWAP32(word);
        std::memcpy(fifoStream.data() + n, &sw, 4);
        FlushFifo();
    }

    WII_FORCEINLINE void EnqueueByte(uint8_t b) { fifoStream.push_back(b); }
    WII_FORCEINLINE void FlushFifo() { if (fifoStream.size() - fifoReadPos >= fifoPendingNeed) ProcessFifo(); }

private:
    uint8_t* mem1 = nullptr;
    size_t   mem1Size = 0;
    uint8_t* mem2 = nullptr;
    size_t   mem2Size = 0;
    std::function<void(uint32_t, const char*)> onXfbCopy;

    WII_NOINLINE const uint8_t* GuestPtrSlow(uint32_t addr, size_t len) const {
        uint8_t top1 = (addr >> 24) & 0xF8;
        if (top1 == 0x00 || top1 == 0x80 || top1 == 0xC0 || top1 == 0xE0) {
            uint32_t off = addr & (uint32_t)(mem1Size - 1);
            return (mem1 && off + len <= mem1Size) ? (mem1 + off) : nullptr;
        }
        uint8_t top2 = (addr >> 24) & 0xFC;
        if (top2 == 0x10 || top2 == 0x90 || top2 == 0xD0) {
            uint32_t off = addr & (uint32_t)(mem2Size - 1);
            return (mem2 && off + len <= mem2Size) ? (mem2 + off) : nullptr;
        }
        return nullptr;
    }

    WII_FORCEINLINE const uint8_t* GuestPtr(uint32_t addr, size_t len = 1) const {
        if ((addr - 0x80000000u) < mem1Size) {
            uint32_t off = addr - 0x80000000u;
            return (mem1 && off + len <= mem1Size) ? (mem1 + off) : nullptr;
        }
        if ((addr - 0x90000000u) < mem2Size) {
            uint32_t off = addr - 0x90000000u;
            return (mem2 && off + len <= mem2Size) ? (mem2 + off) : nullptr;
        }
        return GuestPtrSlow(addr, len);
    }

    WII_FORCEINLINE uint8_t* GuestPtrMut(uint32_t addr, size_t len = 1) {
        return const_cast<uint8_t*>(GuestPtr(addr, len));
    }

    static WII_FORCEINLINE uint16_t BE16(const uint8_t* p) {
        uint16_t v; std::memcpy(&v, p, 2); return WII_BYTESWAP16(v);
    }
    static WII_FORCEINLINE uint32_t BE32(const uint8_t* p) {
        uint32_t v; std::memcpy(&v, p, 4); return WII_BYTESWAP32(v);
    }
    static WII_FORCEINLINE float BEFloat(const uint8_t* p) {
        uint32_t u = BE32(p);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
    static inline float WordAsFloat(uint32_t u) {
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
    static inline float DecodeFogFloat(uint32_t val) {
        uint32_t bits = (((val >> 19) & 1u) << 31) |
                        (((val >> 11) & 0xFFu) << 23) |
                        ((val & 0x7FFu) << 12);
        return WordAsFloat(bits);
    }

    uint8_t ReadMem8(uint32_t addr) const {
        const uint8_t* p = GuestPtr(addr, 1);
        return p ? *p : 0;
    }
    uint16_t ReadMem16(uint32_t addr) const {
        const uint8_t* p = GuestPtr(addr, 2);
        return p ? BE16(p) : 0;
    }
    uint32_t ReadMem32(uint32_t addr) const {
        const uint8_t* p = GuestPtr(addr, 4);
        return p ? BE32(p) : 0;
    }

    static inline int32_t Sign11(uint32_t v) {
        v &= 0x7FFu;
        return (v & 0x400u) ? (int32_t)(v | 0xFFFFF800u) : (int32_t)v;
    }
    static inline bool StageUsesIndirect(const TEVStage& ts) {
        return ts.indMtxSel != 0 || ts.indAlphaSel != 0 || ts.indWrapS != 0 || ts.indWrapT != 0 || ts.indAddPrev;
    }
    static inline int32_t ShiftScaleS17_7(int64_t val, int32_t sh) {
        if (sh < 0) {
            const uint32_t rsh = (uint32_t)(-sh);
            return (rsh >= 63u) ? (int32_t)(val >> 63) : (int32_t)(val >> rsh);
        }
        return (sh < 31) ? (int32_t)((uint64_t)val << (uint32_t)sh) : 0;
    }
    static inline int32_t IndWrapCoord(int32_t coord, uint8_t mode) {
        if (mode == 0) return coord;
        if (mode < 6) return coord & (int32_t)(0xFFFEu >> mode);
        return 0;
    }

    enum TevOpTag : uint8_t { TEVOP_ZERO = 0, TEVOP_COPY_D, TEVOP_MUL_BC, TEVOP_LERP, TEVOP_FULL_CLAMP, TEVOP_GENERIC };
    enum TevFastMode : uint8_t {
        TEV_GENERIC = 0, TEV_CONST, TEV_PASS_RAS, TEV_REPLACE_TEX, TEV_TEX_ONLY_COLOR,
        TEV_TEX_MUL_RAS, TEV_TEX_MUL_CONST, TEV_TEX_MUL_ADD_CONST,
        TEV_TEX_MUL_RAS_CONST, TEV_TEX_LERP_CONST, TEV_DUAL_TEX_MOD, TEV_LERP2_MUL_ADD
    };
    enum TevAlphaMode : uint8_t {
        ALPHA_TEX_MUL_RAS = 0, ALPHA_TEX, ALPHA_RAS, ALPHA_CONST, ALPHA_TEX_MUL_CONST,
        ALPHA_RAS_MUL_CONST, ALPHA_TEX_RAS_CONST, ALPHA_TEX_CONST_RAS, ALPHA_TEX_CONST2,
        ALPHA_RAS_CONST2, ALPHA_LERP_TEXA, ALPHA_LERP_TEXA_CONST, ALPHA_LERP_TEXA_RAS, ALPHA_DUAL_TEX_MUL
    };
    enum PeFastKind : uint8_t { PE_ALPHA_ZALW = 16, PE_ALPHA_ZALW_AT = 17, PE_GENERIC = 18 };
    struct TevStageCompiled { uint8_t cOpTag = TEVOP_GENERIC, aOpTag = TEVOP_GENERIC; bool readsTex = false, readsRas = false; };

    struct QueuedState {
        int32_t scissorX0 = 0, scissorY0 = 0, scissorX1 = 639, scissorY1 = 479;
        uint8_t activeTevStages = 1, numTexGens = 1;
        bool zEnable = true, zUpdate = true;
        uint8_t zFunc = 3;
        bool blendEnable = false, colorUpdate = true, alphaUpdate = true;
        uint8_t efbPixelFormat = 1;
        bool ditherEnabled = false;
        uint8_t srcFactor = 4, dstFactor = 5, blendSubtract = 0;
        uint8_t alphaComp0 = 7, alphaComp1 = 7, alphaLogic = 0, alphaRef0 = 0, alphaRef1 = 0;
        float fogA = 0.0f, fogC = 0.0f;
        uint32_t fogBMag = 0, fogBShft = 0;
        bool fogProj = false;
        uint8_t fogFsel = 0, fogColor[3] = {};
        bool fogRangeEnabled = false;
        float fogRangeCenter = 0.0f, fogRangeW = 1.0f, fogRangeK[12] = {};
        bool alphaAlways = true, alphaSimpleGt = false, identitySwaps = true, hasAnyTex = false, needRas = false, needRas1 = false, usesRegs123 = false;
        uint8_t alphaGtThresh = 0;
        uint8_t usedTcMask = 0, singleTexCoord = 0, peFastKind = PE_GENERIC, texStageCount = 0;
        uint8_t tevFastMode = TEV_GENERIC, tevFastAlphaMode = ALPHA_TEX, tevFastTexS0 = 0, tevFastTexS1 = 1;
        uint8_t tevFastFlags = 0, tevFastSub = 0;
        uint8_t tevFastC0[4] = {}, tevFastC1[4] = {}, tevFastC2[4] = {}, tevFastC3[4] = {}, tevFastC4[4] = {}, texStageIdx[16] = {};
        TevStageCompiled stageInfo[16];
        TEVStage tevStages[16];
        int32_t tevReg[4][4] = {}, tevKonst[4][4] = {}, konstResolved[16][4] = {};
        uint32_t kSelRaw[8] = {};
        uint8_t swapTable[4][4] = {};
        GXTextureState textures[8];
        const CachedTexture* stageTex[16] = {};
        const CachedTexture* singleTexPtr = nullptr;
        uint32_t singleTexWrapS = 0, singleTexWrapT = 0;
        bool singleTexBilinear = false;
        uint8_t singleTexMagFilter = 0, singleTexMinFilter = 0, singleTexMipmapFilter = 0;
        bool singleTexDiagLod = false;
        int8_t singleTexLodBias = 0;
        uint8_t singleTexMaxAniso = 0;
        bool singleTexLodClamp = false;
        uint16_t singleTexMinLod = 0, singleTexMaxLod = 0;
        bool textureFilterEnabled = true, anyMip = false;
        uint8_t kcsel[16] = {}, kasel[16] = {};
        bool hasIndirect = false;
        uint8_t numIndStages = 0, indIMask = 0xFF;
        IndStageCfg indStages[4]{};
        IndMtxCfg indMtx[3]{};
        const CachedTexture* indTex[4] = {};
    };

    struct QueuedTri {
        RasterVertex v0, v1, v2;
        uint32_t stateIdx = 0;
        int32_t minX = 0, maxX = 0, minY = 0, maxY = 0;
        float area = 0.0f;
        double invArea = 0.0;
        float sign = 1.0f;
        uint32_t flatZ24 = 0;
        bool affine = true;
        bool flatColor = false;
        bool flatZ = false;
    };

    struct VtxAttrLayout {
        uint8_t mode = 0, cnt = 0, fmt = 0, sz = 0, elemSz = 1;
        float scale = 1.0f;
    };
    struct VtxFmtLayout {
        uint16_t byteSize = 0, posMtxOff = 0xFFFFu, posOff = 0, col0Off = 0, col1Off = 0, nrmOff = 0xFFFFu;
        uint16_t texMtxOff[8] = {0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
        uint16_t texOff[8] = {};
        VtxAttrLayout pos, col0, col1, nrm, tex[8];
        bool dirty = true;
    };
    mutable VtxFmtLayout vtxFmtCache[8];

    std::vector<RasterVertex> tvScratch;
    std::vector<QueuedState> pendingStates;
    std::vector<QueuedTri> pendingTris;
    uint64_t totalBboxPx = 0;
    uint64_t batchPerspTris = 0;
    uint64_t batchSlowTevTris = 0;
    int32_t batchMinY = (int32_t)(EFB_MAX_H * MAX_INTERNAL_SCALE);
    int32_t batchMaxY = -1;
    bool stateDirty = true;

    static constexpr int32_t STRIP_H = 8;
    static constexpr uint32_t NUM_STRIPS = EFB_MAX_H * MAX_INTERNAL_SCALE / STRIP_H;
    std::vector<std::thread> workers;
    std::mutex poolMtx;
    std::condition_variable poolCvWork;
    std::condition_variable poolCvDone;
    uint64_t workEpoch = 0;
    std::atomic<uint32_t> workersActive{0};
    bool stopWorkers = false;
    std::vector<uint64_t> workerPx;
    std::atomic<uint32_t> poolNextStrip{0};
    uint32_t poolTotalStrips = 0;
    uint32_t stripCounts[NUM_STRIPS] = {};
    uint32_t stripOffsets[NUM_STRIPS + 1] = {};
    uint32_t stripCursor[NUM_STRIPS] = {};
    std::vector<uint32_t> stripTriIdx;
    std::vector<uint32_t> activeStrips;

    // Stato di sincronizzazione col backend hardware (vedi IGxHwBackend).
    bool hwGpuDirty = false; // il render target GPU contiene disegni non ancora letti su CPU
    bool hwCpuDirty = false; // efbColor/efbDepth24 sono piu' recenti del render target GPU
    std::vector<GxHwTri> hwTrisScratch;
    std::vector<GxHwState> hwStatesScratch;

    bool HwActive() const { return hwEnabled && hwBackend && hwBackend->IsReady(); }

    // Porta il contenuto GPU in efbColor/efbDepth24. Ritorna false se il readback fallisce
    // (il chiamante ripiega sul percorso CPU gia' presente).
    bool SyncHwToCpu() {
        if (!HwActive() || !hwGpuDirty) return true;
        if (!hwBackend->ReadbackEfb(efbColor, efbDepth24, efbW, efbH)) return false;
        hwGpuDirty = false;
        return true;
    }

    static void ConvertHwVertex(const RasterVertex& s, GxHwVertex& d) {
        d.sx = s.sx; d.sy = s.sy; d.sz = s.sz; d.invW = s.invW;
        std::memcpy(d.c0, s.c, 4);
        std::memcpy(d.c1, s.c1, 4);
        std::memcpy(d.u, s.u, sizeof(d.u));
        std::memcpy(d.v, s.v, sizeof(d.v));
    }

    void BuildHwSubmission() {
        hwStatesScratch.clear();
        hwStatesScratch.resize(pendingStates.size());
        for (size_t i = 0; i < pendingStates.size(); ++i) {
            const QueuedState& q = pendingStates[i];
            GxHwState& h = hwStatesScratch[i];
            h.scissorX0 = q.scissorX0; h.scissorY0 = q.scissorY0;
            h.scissorX1 = q.scissorX1; h.scissorY1 = q.scissorY1;
            h.activeTevStages = q.activeTevStages;
            h.zEnable = q.zEnable; h.zUpdate = q.zUpdate; h.zFunc = q.zFunc;
            h.blendEnable = q.blendEnable; h.colorUpdate = q.colorUpdate; h.alphaUpdate = q.alphaUpdate;
            h.efbPixelFormat = q.efbPixelFormat; h.ditherEnabled = q.ditherEnabled;
            h.srcFactor = q.srcFactor; h.dstFactor = q.dstFactor; h.blendSubtract = q.blendSubtract;
            h.alphaComp0 = q.alphaComp0; h.alphaComp1 = q.alphaComp1; h.alphaLogic = q.alphaLogic;
            h.alphaRef0 = q.alphaRef0; h.alphaRef1 = q.alphaRef1;
            h.fogA = q.fogA; h.fogC = q.fogC; h.fogBMag = q.fogBMag; h.fogBShft = q.fogBShft;
            h.fogProj = q.fogProj; h.fogFsel = q.fogFsel;
            std::memcpy(h.fogColor, q.fogColor, 3);
            h.fogRangeEnabled = q.fogRangeEnabled;
            h.fogRangeCenter = q.fogRangeCenter; h.fogRangeW = q.fogRangeW;
            std::memcpy(h.fogRangeK, q.fogRangeK, sizeof(h.fogRangeK));
            h.textureFilterEnabled = q.textureFilterEnabled;
            h.identitySwaps = q.identitySwaps; h.hasIndirect = q.hasIndirect; h.usesRegs123 = q.usesRegs123;
            std::memcpy(h.tevStages, q.tevStages, sizeof(h.tevStages));
            std::memcpy(h.tevReg, q.tevReg, sizeof(h.tevReg));
            std::memcpy(h.konst, q.konstResolved, sizeof(h.konst));
            std::memcpy(h.swapTable, q.swapTable, sizeof(h.swapTable));
            for (int s = 0; s < 16; ++s) {
                h.stageReadsTex[s] = q.stageInfo[s].readsTex;
                h.stageReadsRas[s] = q.stageInfo[s].readsRas;
            }
            std::memcpy(h.textures, q.textures, sizeof(h.textures));
            std::memcpy(h.stageTex, q.stageTex, sizeof(h.stageTex));
            h.numIndStages = q.numIndStages; h.indIMask = q.indIMask;
            std::memcpy(h.indStages, q.indStages, sizeof(h.indStages));
            std::memcpy(h.indMtx, q.indMtx, sizeof(h.indMtx));
            std::memcpy(h.indTex, q.indTex, sizeof(h.indTex));
        }
        hwTrisScratch.clear();
        hwTrisScratch.resize(pendingTris.size());
        for (size_t i = 0; i < pendingTris.size(); ++i) {
            GxHwTri& t = hwTrisScratch[i];
            ConvertHwVertex(pendingTris[i].v0, t.v[0]);
            ConvertHwVertex(pendingTris[i].v1, t.v[1]);
            ConvertHwVertex(pendingTris[i].v2, t.v[2]);
            t.stateIdx = pendingTris[i].stateIdx;
        }
    }

    void RunPoolStrips(uint64_t& localPx) {
        for (;;) {
            const uint32_t idx = poolNextStrip.fetch_add(1, std::memory_order_relaxed);
            if (idx >= poolTotalStrips) break;
            const uint32_t s = activeStrips[idx];
            const int32_t y0Band = (int32_t)(s * (uint32_t)STRIP_H);
            const int32_t y1Band = y0Band + STRIP_H;
            const uint32_t end = stripOffsets[s + 1];
            for (uint32_t k = stripOffsets[s]; k < end; ++k) {
                const auto& tri = pendingTris[stripTriIdx[k]];
                RasterizeTriSlice(tri, pendingStates[tri.stateIdx], y0Band, y1Band, localPx);
            }
        }
    }

    void InitWorkers() {
        const uint32_t nWorkers = std::clamp(std::thread::hardware_concurrency(), 2u, 16u) - 1u;
        workerPx.assign(nWorkers, 0);
        for (uint32_t tid = 0; tid < nWorkers; ++tid) {
            workers.emplace_back([this, tid]() {
                uint64_t seenEpoch = 0;
                for (;;) {
                    {
                        std::unique_lock<std::mutex> lk(poolMtx);
                        poolCvWork.wait(lk, [&] { return stopWorkers || workEpoch != seenEpoch; });
                        if (stopWorkers) return;
                        seenEpoch = workEpoch;
                    }
                    uint64_t localPx = 0;
                    RunPoolStrips(localPx);
                    workerPx[tid] = localPx;
                    if (workersActive.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
                        std::lock_guard<std::mutex> lk(poolMtx);
                        poolCvDone.notify_one();
                    }
                }
            });
        }
    }

    WII_NOINLINE void ProcessFifo() {
        if (fifoReadPos >= fifoStream.size()) {
            fifoStream.clear();
            fifoReadPos = 0;
            fifoPendingNeed = 0;
            return;
        }
        ProcessStreamPtr(fifoStream.data(), fifoStream.size(), fifoReadPos, false, &fifoPendingNeed);
        if (fifoReadPos >= fifoStream.size()) {
            fifoStream.clear();
            fifoReadPos = 0;
            fifoPendingNeed = 0;
        } else if (fifoReadPos >= 65536) {
            fifoStream.erase(fifoStream.begin(), fifoStream.begin() + fifoReadPos);
            fifoReadPos = 0;
        }
    }

    void ProcessStreamPtr(const uint8_t* stream, size_t sz, size_t& cursor, bool inDisplayList, size_t* outNeed = nullptr) {
        uint64_t gp0 = inDisplayList ? 0 : ProfUs();
        uint64_t gc0 = inDisplayList ? 0 : ProfCyc();

        while (cursor < sz) {
            uint8_t cmd = stream[cursor];

            // 0x00: NOP (padding / GX_Flush)
            if (cmd == 0x00) {
                cursor++;
                continue;
            }

            // 0x08: Load CP Register (6 bytes)
            if (cmd == 0x08) {
                if (cursor + 6 > sz) { if (outNeed) *outNeed = 6; break; }
                uint8_t reg = stream[cursor + 1];
                uint32_t val = BE32(&stream[cursor + 2]);
                HandleCPRegister(reg, val);
                cursor += 6;
                continue;
            }

            // 0x10: Load XF Register (5 + 4*count bytes)
            if (cmd == 0x10) {
                if (cursor + 5 > sz) { if (outNeed) *outNeed = 5; break; }
                uint16_t lenMinus1 = BE16(&stream[cursor + 1]);
                uint16_t xfAddr = BE16(&stream[cursor + 3]);
                uint32_t count = (uint32_t)(lenMinus1 & 0xFFFF) + 1;
                if (count > 256) { cursor++; continue; } // guardia contro stream corrotti
                size_t needed = 5 + (size_t)count * 4;
                if (cursor + needed > sz) { if (outNeed) *outNeed = needed; break; }
                if ((uint32_t)xfAddr + count <= 0x1000) {
                    const uint8_t* p = &stream[cursor + 5];
                    uint32_t* dst = &xfMem[xfAddr];
                    for (uint32_t i = 0; i < count; ++i) dst[i] = BE32(p + i * 4);
                } else {
                    for (uint32_t i = 0; i < count; ++i) {
                        HandleXFRegister((uint16_t)(xfAddr + i), BE32(&stream[cursor + 5 + i * 4]));
                    }
                }
                cursor += needed;
                continue;
            }

            // 0x20/0x28/0x30/0x38: Load XF Matrix Indexed (5 bytes)
            if (cmd == 0x20 || cmd == 0x28 || cmd == 0x30 || cmd == 0x38) {
                if (cursor + 5 > sz) { if (outNeed) *outNeed = 5; break; }
                uint16_t index = BE16(&stream[cursor + 1]);
                uint16_t info  = BE16(&stream[cursor + 3]);
                uint32_t count = ((info >> 12) & 0xF) + 1;
                uint16_t xfAddr = info & 0xFFF;
                uint32_t arrIdx = (cmd == 0x20) ? 12 : (cmd == 0x28) ? 13 : (cmd == 0x30) ? 14 : 15;
                uint32_t base = arrayBase[arrIdx];
                uint32_t stride = arrayStride[arrIdx];
                uint32_t srcAddr = base + (uint32_t)index * stride;
                if (const uint8_t* p = GuestPtr(srcAddr, (size_t)count * 4)) {
                    if ((uint32_t)xfAddr + count <= 0x1000) {
                        uint32_t* dst = &xfMem[xfAddr];
                        for (uint32_t i = 0; i < count; ++i) dst[i] = BE32(p + i * 4);
                    } else {
                        for (uint32_t i = 0; i < count; ++i) {
                            HandleXFRegister((uint16_t)(xfAddr + i), BE32(p + i * 4));
                        }
                    }
                } else {
                    for (uint32_t i = 0; i < count; ++i) {
                        HandleXFRegister((uint16_t)(xfAddr + i), ReadMem32(srcAddr + i * 4));
                    }
                }
                cursor += 5;
                continue;
            }

            // 0x40: Call Display List (9 bytes)
            if (cmd == 0x40) {
                if (cursor + 9 > sz) { if (outNeed) *outNeed = 9; break; }
                uint32_t dlAddr = BE32(&stream[cursor + 1]);
                uint32_t dlSize = BE32(&stream[cursor + 5]);
                uint32_t phys = dlAddr & 0x1FFFFFFFu;
                bool validDl = (!inDisplayList && phys >= 0x4000u && (dlAddr & 0x1Fu) == 0u &&
                                dlSize > 0u && dlSize <= 16u * 1024u * 1024u);
                cursor += 9;
                if (validDl) {
                    const uint8_t* ptr = GuestPtr(dlAddr, dlSize);
                    if (ptr) {
                        size_t dlCursor = 0;
                        ProcessStreamPtr(ptr, dlSize, dlCursor, true, nullptr);
                    }
                }
                continue;
            }

            // 0x48: Invalidate Vertex Cache (1 byte)
            if (cmd == 0x48) {
                cursor++;
                continue;
            }

            // 0x61: Load BP Register (5 bytes)
            if (cmd == 0x61) {
                if (cursor + 5 > sz) { if (outNeed) *outNeed = 5; break; }
                uint8_t reg = stream[cursor + 1];
                uint32_t val = BE32(&stream[cursor + 1]) & 0x00FFFFFFu;
                HandleBPRegister(reg, val);
                cursor += 5;
                continue;
            }

            // 0x80..0xBF: Draw Primitive
            if ((cmd & 0x80) != 0 && (cmd & 0x78) <= 0x38) {
                if (cursor + 3 > sz) { if (outNeed) *outNeed = 3; break; }
                uint8_t primType = cmd & 0xF8;
                uint8_t vtxFmt = cmd & 0x07;
                uint16_t vtxCount = BE16(&stream[cursor + 1]);
                size_t vtxSize = GetVtxFmtLayout(vtxFmt).byteSize;
                size_t totalBytes = (size_t)vtxCount * vtxSize;
                size_t needed = 3 + totalBytes;
                if (cursor + needed > sz) { if (outNeed) *outNeed = needed; break; }

                size_t vcur = cursor + 3;
                if (vtxCount > 0 && vtxSize > 0) {
                    EmitDrawPrimitive(primType, vtxFmt, vtxCount, &stream[vcur]);
                }
                cursor += needed;
                continue;
            }

            // Altro byte sconosciuto
            if (onDebugLog && dbgUnknownLogs < 24u) {
                ++dbgUnknownLogs;
                char b[256];
                snprintf(b, sizeof(b), "[GX-UNK #%u] cmd=%02X cursor=%zu sz=%zu dl=%d next4=%02X%02X%02X%02X",
                    dbgUnknownLogs, (unsigned)cmd, cursor, sz, inDisplayList ? 1 : 0,
                    (cursor + 1 < sz) ? stream[cursor + 1] : 0u,
                    (cursor + 2 < sz) ? stream[cursor + 2] : 0u,
                    (cursor + 3 < sz) ? stream[cursor + 3] : 0u,
                    (cursor + 4 < sz) ? stream[cursor + 4] : 0u);
                onDebugLog(b);
            }
            cursor++;
        }

        if (!inDisplayList) { g_Prof.usGxProcess += ProfUs() - gp0; g_Prof.cycGxProc += ProfCyc() - gc0; }
    }

    void HandleCPRegister(uint8_t reg, uint32_t val) {
        if (reg == 0x30) {
            curPosMtxIdx = val & 0x3F;
            curTexMtxIdx[0] = (val >> 6) & 0x3F;
            curTexMtxIdx[1] = (val >> 12) & 0x3F;
            curTexMtxIdx[2] = (val >> 18) & 0x3F;
            curTexMtxIdx[3] = (val >> 24) & 0x3F;
        } else if (reg == 0x40) {
            curTexMtxIdx[4] = val & 0x3F;
            curTexMtxIdx[5] = (val >> 6) & 0x3F;
            curTexMtxIdx[6] = (val >> 12) & 0x3F;
            curTexMtxIdx[7] = (val >> 18) & 0x3F;
        } else if (reg >= 0x50 && reg <= 0x57) {
            for (int i = 0; i < 8; ++i) { vcdLo[i] = val; vtxFmtCache[i].dirty = true; }
        } else if (reg >= 0x60 && reg <= 0x67) {
            for (int i = 0; i < 8; ++i) { vcdHi[i] = val; vtxFmtCache[i].dirty = true; }
        } else if (reg >= 0x70 && reg <= 0x77) {
            vatA[reg - 0x70] = val;
            vtxFmtCache[reg - 0x70].dirty = true;
        } else if (reg >= 0x80 && reg <= 0x87) {
            vatB[reg - 0x80] = val;
            vtxFmtCache[reg - 0x80].dirty = true;
        } else if (reg >= 0x90 && reg <= 0x97) {
            vatC[reg - 0x90] = val;
            vtxFmtCache[reg - 0x90].dirty = true;
        } else if (reg >= 0xA0 && reg <= 0xAF) {
            arrayBase[reg - 0xA0] = val;
        } else if (reg >= 0xB0 && reg <= 0xBF) {
            arrayStride[reg - 0xB0] = val;
        }
    }

    void HandleXFRegister(uint16_t addr, uint32_t val) {
        if (addr < 0x1000) {
            xfMem[addr] = val;
            return;
        }
        switch (addr) {
            case 0x1009: numColorChans = (uint8_t)(val & 3); break;
            case 0x100A: xfAmbColor[0] = val; break;
            case 0x100B: xfAmbColor[1] = val; break;
            case 0x100C: xfMatColor[0] = val; break;
            case 0x100D: xfMatColor[1] = val; break;
            case 0x100E: case 0x100F: case 0x1010: case 0x1011:
                xfColorChan[addr - 0x100E] = val; break;
            case 0x1018:
                curPosMtxIdx = val & 0x3F;
                curTexMtxIdx[0] = (val >> 6) & 0x3F;
                curTexMtxIdx[1] = (val >> 12) & 0x3F;
                curTexMtxIdx[2] = (val >> 18) & 0x3F;
                curTexMtxIdx[3] = (val >> 24) & 0x3F;
                break;
            case 0x1019:
                curTexMtxIdx[4] = val & 0x3F;
                curTexMtxIdx[5] = (val >> 6) & 0x3F;
                curTexMtxIdx[6] = (val >> 12) & 0x3F;
                curTexMtxIdx[7] = (val >> 18) & 0x3F;
                break;
            case 0x101A: vpHalfW  = WordAsFloat(val); break;
            case 0x101B: vpHalfH  = WordAsFloat(val); break;
            case 0x101C: vpZRange = WordAsFloat(val); break;
            case 0x101D: vpOffX   = WordAsFloat(val); break;
            case 0x101E: vpOffY   = WordAsFloat(val); break;
            case 0x101F: vpOffZ   = WordAsFloat(val); break;
            case 0x1020: case 0x1021: case 0x1022:
            case 0x1023: case 0x1024: case 0x1025:
                projParams[addr - 0x1020] = WordAsFloat(val); break;
            case 0x1026: projType = val; break;
            case 0x103F: numTexGens = (uint8_t)(val & 0xF); stateDirty = true; break;
            default:
                if (addr >= 0x1040 && addr <= 0x1047) {
                    xfTexGen[addr - 0x1040] = val;
                }
                break;
        }
    }

    void HandleBPRegister(uint8_t reg, uint32_t val) {
        if (reg == 0x00 || (reg >= 0x06 && reg <= 0x1F) || reg == 0x20 || reg == 0x21 ||
            (reg >= 0x25 && reg <= 0x2F) || reg == 0x40 || reg == 0x41 || reg == 0x43 ||
            (reg >= 0x64 && reg <= 0xBB) || (reg >= 0xC0 && reg <= 0xFD)) {
            stateDirty = true;
        }
        if (reg == 0x00) { // GENMODE
            numTexGens = (uint8_t)(val & 0xF);
            numColorChans = (uint8_t)((val >> 4) & 7);
            activeTevStages = (uint8_t)(((val >> 10) & 0xF) + 1);
            cullMode = (uint8_t)((val >> 14) & 3);
            numIndStages = (uint8_t)((val >> 16) & 7);
        } else if (reg >= 0x06 && reg <= 0x0E) { // IND_MTXA/B/C slots 0..2
            const uint8_t d = reg - 0x06;
            const uint8_t slot = d / 3, col = d % 3;
            indMtx[slot].m[0][col] = (int16_t)Sign11(val);
            indMtx[slot].m[1][col] = (int16_t)Sign11(val >> 11);
            const uint8_t sh = (uint8_t)(col * 2);
            indMtxScaleBits[slot] = (uint8_t)((indMtxScaleBits[slot] & ~(3u << sh)) | (((val >> 22) & 3u) << sh));
            indMtx[slot].scaleExp = (int32_t)indMtxScaleBits[slot] - 17;
        } else if (reg == 0x0F) { // IND_IMASK
            indIMask = (uint8_t)(val & 0xFF);
        } else if (reg >= 0x10 && reg <= 0x1F) { // IND_CMD0..15
            auto& ts = tevStages[reg - 0x10];
            ts.indStage    = (uint8_t)(val & 3u);
            ts.indFmt      = (uint8_t)((val >> 2) & 3u);
            ts.indBias     = (uint8_t)((val >> 4) & 7u);
            ts.indAlphaSel = (uint8_t)((val >> 7) & 3u);
            ts.indMtxSel   = (uint8_t)((val >> 9) & 0xFu);
            ts.indWrapS    = (uint8_t)((val >> 13) & 7u);
            ts.indWrapT    = (uint8_t)((val >> 16) & 7u);
            ts.indUtcLod   = ((val >> 19) & 1u) != 0;
            ts.indAddPrev  = ((val >> 20) & 1u) != 0;
        } else if (reg == 0x20) { // SCISSOR_TL
            // GX scissor coords include the same +342 EFB origin the viewport does (FIFA 15 sets 342,342 for a full-screen rect).
            scissorY0 = (int32_t)(val & 0xFFF) - 342;
            scissorX0 = (int32_t)((val >> 12) & 0xFFF) - 342;
        } else if (reg == 0x21) { // SCISSOR_BR
            scissorY1 = (int32_t)(val & 0xFFF) - 342;
            scissorX1 = (int32_t)((val >> 12) & 0xFFF) - 342;
        } else if (reg == 0x25 || reg == 0x26) { // RAS1_SS0/1
            const uint8_t base = (reg == 0x26) ? 2 : 0;
            indStages[base + 0].scaleS = (uint8_t)(val & 0xFu);
            indStages[base + 0].scaleT = (uint8_t)((val >> 4) & 0xFu);
            indStages[base + 1].scaleS = (uint8_t)((val >> 8) & 0xFu);
            indStages[base + 1].scaleT = (uint8_t)((val >> 12) & 0xFu);
        } else if (reg == 0x27) { // RAS1_IREF
            for (uint8_t i = 0; i < 4; ++i) {
                const uint32_t s = val >> (i * 6);
                indStages[i].texMap   = (uint8_t)(s & 7u);
                indStages[i].texCoord = (uint8_t)((s >> 3) & 7u);
            }
        } else if (reg >= 0x28 && reg <= 0x2F) { // TEV_ORDER
            uint8_t s0 = (reg - 0x28) * 2;
            uint8_t s1 = s0 + 1;
            if (s0 < 16) {
                tevStages[s0].texMap = val & 7;
                tevStages[s0].texCoord = (val >> 3) & 7;
                tevStages[s0].texEnable = ((val >> 6) & 1) != 0;
                tevStages[s0].rasChan = (val >> 7) & 7;
            }
            if (s1 < 16) {
                tevStages[s1].texMap = (val >> 12) & 7;
                tevStages[s1].texCoord = (val >> 15) & 7;
                tevStages[s1].texEnable = ((val >> 18) & 1) != 0;
                tevStages[s1].rasChan = (val >> 19) & 7;
            }
        } else if (reg == 0x40) { // ZMODE
            zEnable = (val & 1) != 0;
            zFunc = (val >> 1) & 7;
            zUpdate = ((val >> 4) & 1) != 0;
        } else if (reg == 0x41) { // CMODE0
            blendEnable = (val & 1) != 0;
            ditherEnabled = ((val >> 2) & 1) != 0;
            colorUpdate = ((val >> 3) & 1) != 0;
            alphaUpdate = ((val >> 4) & 1) != 0;
            dstFactor = (val >> 5) & 7;
            srcFactor = (val >> 8) & 7;
            blendSubtract = (val >> 11) & 1;
        } else if (reg == 0x43) { // PECONTROL (EFB pixel/depth format)
            efbPixelFormat = (uint8_t)(val & 7u);
        } else if (reg == 0x45) { // PE_FINISH
            if (!pendingTris.empty()) FlushRasterBatch();
            peStatus |= 0x08;
        } else if (reg == 0x47 || reg == 0x48) { // PE_TOKEN
            peToken = (uint16_t)(val & 0xFFFF);
            peStatus |= 0x04;
        } else if (reg == 0x49) { // EFB_SRC_TOP_LEFT
            efbCopySrcX = val & 0x3FF;
            efbCopySrcY = (val >> 10) & 0x3FF;
        } else if (reg == 0x4A) { // EFB_SRC_WH
            efbCopySrcW = (val & 0x3FF) + 1;
            efbCopySrcH = ((val >> 10) & 0x3FF) + 1;
        } else if (reg == 0x4B) { // COPY_DST_ADDR
            xfbCopyDstAddr = (val & 0x00FFFFFFu) << 5;
        } else if (reg == 0x4D) { // XFB_COPY_STRIDE
            xfbCopyStrideBytes = (val & 0x3FF) << 5;
        } else if (reg == 0x4F) { // CLEAR_AR
            clearColor[3] = (uint8_t)((val >> 8) & 0xFF);
            clearColor[0] = (uint8_t)(val & 0xFF);
        } else if (reg == 0x50) { // CLEAR_GB
            clearColor[1] = (uint8_t)((val >> 8) & 0xFF);
            clearColor[2] = (uint8_t)(val & 0xFF);
        } else if (reg == 0x51) { // CLEAR_Z
            clearZ = val & 0x00FFFFFFu;
        } else if (reg == 0x52) { // PE_COPY_EXECUTE (GX_CopyDisp / GX_CopyTex)
            ExecuteEFBCopy(val);
        } else if (reg == 0x53) { // COPY_FILTER weights 0..3
            copyFilterLo = val;
        } else if (reg == 0x54) { // COPY_FILTER weights 4..6
            copyFilterHi = val;
        } else if (reg == 0x64) { // LOAD_TLUT0
            tmemToTlut[0].addr = (val & 0x00FFFFFFu) << 5;
        } else if (reg == 0x65) { // LOAD_TLUT1
            uint32_t tmem = (val & 0x3FF) * 16; // in blocchi da 32 byte = 16 entry uint16
            uint32_t count = ((val >> 10) & 0x3FF) * 16;
            uint32_t src = tmemToTlut[0].addr;
            if (count > 0 && count <= 0x4000) {
                for (uint32_t i = 0; i < count; ++i) {
                    if (tmem + i < 0x4000) {
                        tmemTlut[tmem + i] = ReadMem16(src + i * 2);
                    }
                }
            }
            ++tlutEpoch;
        } else if (reg == 0x66) { // TX_INVALIDATE
            // Content-verified texture cache validates signatures on lookup.
        } else if ((reg >= 0x80 && reg <= 0x83) || (reg >= 0xA0 && reg <= 0xA3)) { // TX_SETMODE0
            uint8_t idx = (reg >= 0xA0) ? (4 + (reg - 0xA0)) : (reg - 0x80);
            auto& tx = textures[idx];
            tx.wrapS = val & 3;
            tx.wrapT = (val >> 2) & 3;
            tx.magFilter = (uint8_t)((val >> 4) & 1u);
            tx.mipmapFilter = (uint8_t)((val >> 5) & 3u);
            tx.minFilter = (uint8_t)((val >> 7) & 1u);
            tx.diagLod = ((val >> 8) & 1u) != 0;
            tx.lodBias = (int8_t)((val >> 9) & 0xFFu);
            tx.maxAniso = (uint8_t)((val >> 19) & 3u);
            tx.lodClamp = ((val >> 21) & 1u) != 0;
        } else if ((reg >= 0x84 && reg <= 0x87) || (reg >= 0xA4 && reg <= 0xA7)) { // TX_SETMODE1
            uint8_t idx = (reg >= 0xA4) ? (4 + (reg - 0xA4)) : (reg - 0x84);
            auto& tx = textures[idx];
            tx.minLod = (uint16_t)(val & 0xFFu);
            tx.maxLod = (uint16_t)((val >> 8) & 0xFFu);
        } else if ((reg >= 0x88 && reg <= 0x8B) || (reg >= 0xA8 && reg <= 0xAB)) {
            uint8_t idx = (reg >= 0xA8) ? (4 + (reg - 0xA8)) : (reg - 0x88);
            textures[idx].width  = (val & 0x3FF) + 1;
            textures[idx].height = ((val >> 10) & 0x3FF) + 1;
            textures[idx].format = (val >> 20) & 0xF;
        } else if ((reg >= 0x94 && reg <= 0x97) || (reg >= 0xB4 && reg <= 0xB7)) { // TX_SETIMAGE3 (indirizzo RAM)
            uint8_t idx = (reg >= 0xB4) ? (4 + (reg - 0xB4)) : (reg - 0x94);
            textures[idx].addr = (val & 0x00FFFFFFu) << 5;
        } else if ((reg >= 0x98 && reg <= 0x9B) || (reg >= 0xB8 && reg <= 0xBB)) { // TX_SETTLUT
            uint8_t idx = (reg >= 0xB8) ? (4 + (reg - 0xB8)) : (reg - 0x98);
            textures[idx].tmemOffset = (val & 0x3FF) * 16;
            textures[idx].tlutFmt = (val >> 10) & 3;
        } else if (reg >= 0xC0 && reg <= 0xDF) {
            uint8_t stageIdx = (reg - 0xC0) >> 1;
            if (stageIdx < 16) {
                if ((reg & 1) == 0) {
                    tevStages[stageIdx].colorInA = (val >> 12) & 0xF;
                    tevStages[stageIdx].colorInB = (val >> 8) & 0xF;
                    tevStages[stageIdx].colorInC = (val >> 4) & 0xF;
                    tevStages[stageIdx].colorInD = val & 0xF;
                    tevStages[stageIdx].colorBias = (val >> 16) & 3;
                    tevStages[stageIdx].colorOp   = (val >> 18) & 1;
                    tevStages[stageIdx].colorClamp = (val >> 19) & 1;
                    tevStages[stageIdx].colorScale = (val >> 20) & 3;
                    tevStages[stageIdx].colorRegId = (val >> 22) & 3;
                } else {
                    tevStages[stageIdx].rswap = val & 3;
                    tevStages[stageIdx].tswap = (val >> 2) & 3;
                    tevStages[stageIdx].alphaInA = (val >> 13) & 7;
                    tevStages[stageIdx].alphaInB = (val >> 10) & 7;
                    tevStages[stageIdx].alphaInC = (val >> 7) & 7;
                    tevStages[stageIdx].alphaInD = (val >> 4) & 7;
                    tevStages[stageIdx].alphaBias = (val >> 16) & 3;
                    tevStages[stageIdx].alphaOp   = (val >> 18) & 1;
                    tevStages[stageIdx].alphaClamp = (val >> 19) & 1;
                    tevStages[stageIdx].alphaScale = (val >> 20) & 3;
                    tevStages[stageIdx].alphaRegId = (val >> 22) & 3;
                }
            }
        } else if (reg >= 0xE0 && reg <= 0xE7) {
            uint8_t regId = (reg - 0xE0) >> 1;
            bool isKonst = ((val >> 23) & 1) != 0;
            int32_t (*tbl)[4] = isKonst ? tevKonst : tevReg;
            if ((reg & 1) == 0) {
                tbl[regId][0] = Sign11(val);
                tbl[regId][3] = Sign11(val >> 12);
            } else {
                tbl[regId][2] = Sign11(val);
                tbl[regId][1] = Sign11(val >> 12);
            }
        } else if (reg == 0xE8) { // FOG_RANGE_BASE
            fogRangeCenterReg = (int32_t)(val & 0x3FFu);
            fogRangeEnabled = ((val >> 10) & 1u) != 0;
        } else if (reg >= 0xE9 && reg <= 0xED) { // FOG_RANGE_K
            const uint32_t lo = (val >> 12) & 0xFFFu, hi = val & 0xFFFu;
            fogRangeK[(reg - 0xE9) * 2 + 0] = (float)lo * (4.0f / 256.0f);
            fogRangeK[(reg - 0xE9) * 2 + 1] = (float)hi * (4.0f / 256.0f);
        } else if (reg == 0xEE) { // FOG_PARAM_0 (A)
            fogA = DecodeFogFloat(val);
        } else if (reg == 0xEF) { // FOG_PARAM_1 (b_mag)
            fogBMag = val & 0x00FFFFFFu;
        } else if (reg == 0xF0) { // FOG_PARAM_2 (b_shft)
            fogBShft = val & 0x1Fu;
        } else if (reg == 0xF1) { // FOG_PARAM_3 (C + proj + fsel)
            fogC = DecodeFogFloat(val);
            fogProj = ((val >> 20) & 1u) != 0;
            fogFsel = (uint8_t)((val >> 21) & 7u);
        } else if (reg == 0xF2) { // FOG_COLOR
            fogColor[0] = (uint8_t)((val >> 16) & 0xFFu);
            fogColor[1] = (uint8_t)((val >> 8) & 0xFFu);
            fogColor[2] = (uint8_t)(val & 0xFFu);
        } else if (reg == 0xF3) { // ALPHAFUNC
            alphaRef0 = (uint8_t)(val & 0xFF);
            alphaRef1 = (uint8_t)((val >> 8) & 0xFF);
            alphaComp0 = (uint8_t)((val >> 16) & 7);
            alphaComp1 = (uint8_t)((val >> 19) & 7);
            alphaLogic = (uint8_t)((val >> 22) & 3);
        } else if (reg >= 0xF6 && reg <= 0xFD) {
            uint8_t idx = reg - 0xF6;
            if ((idx & 1) == 0) {
                uint8_t t = idx >> 1;
                swapTable[t][0] = val & 3;
                swapTable[t][1] = (val >> 2) & 3;
            } else {
                uint8_t t = idx >> 1;
                swapTable[t][2] = val & 3;
                swapTable[t][3] = (val >> 2) & 3;
            }
            if (idx * 2 < 16) {
                // KSEL color/alpha per due stadi
            }
            tevKSel[idx] = (uint8_t)((val >> 4) & 0xFF);
            // Conserviamo i 20 bit completi per KCSEL/KASEL negli array separati:
            kSelRaw[idx] = val;
        }
    }

    uint32_t kSelRaw[8] = {};

    static inline size_t CoordSize(uint8_t fmt, uint8_t cnt) {
        size_t elemSz = (fmt <= 1) ? 1 : (fmt <= 3) ? 2 : 4;
        return elemSz * cnt;
    }

    static inline size_t ColorSize(uint8_t fmt) {
        switch (fmt) {
            case 0: case 3: return 2;
            case 1: case 4: return 3;
            default:        return 4;
        }
    }

    static constexpr float kPow2Neg[32] = {
        1.0f, 0x1p-1f, 0x1p-2f, 0x1p-3f, 0x1p-4f, 0x1p-5f, 0x1p-6f, 0x1p-7f,
        0x1p-8f, 0x1p-9f, 0x1p-10f, 0x1p-11f, 0x1p-12f, 0x1p-13f, 0x1p-14f, 0x1p-15f,
        0x1p-16f, 0x1p-17f, 0x1p-18f, 0x1p-19f, 0x1p-20f, 0x1p-21f, 0x1p-22f, 0x1p-23f,
        0x1p-24f, 0x1p-25f, 0x1p-26f, 0x1p-27f, 0x1p-28f, 0x1p-29f, 0x1p-30f, 0x1p-31f
    };

    const VtxFmtLayout& GetVtxFmtLayout(uint8_t vtxFmt) const {
        vtxFmt &= 7;
        VtxFmtLayout& L = vtxFmtCache[vtxFmt];
        if (!L.dirty) return L;
        const uint32_t lo = vcdLo[vtxFmt], hi = vcdHi[vtxFmt];
        const uint32_t a = vatA[vtxFmt], b = vatB[vtxFmt], c = vatC[vtxFmt];
        const bool byteDequant = ((a >> 30) & 1) != 0;
        size_t off = 0;

        L.posMtxOff = (lo & 1) ? (uint16_t)off++ : 0xFFFFu;
        for (int t = 0; t < 8; ++t) L.texMtxOff[t] = (lo & (2u << t)) ? (uint16_t)off++ : 0xFFFFu;

        auto MakeAttr = [&](uint8_t mode, uint8_t cnt, uint8_t fmt, uint8_t shft, uint8_t directSz, uint16_t& outOff, VtxAttrLayout& out) {
            uint8_t esz = (fmt <= 1) ? 1u : (fmt <= 3) ? 2u : 4u;
            out = {mode, cnt, fmt, directSz, esz, (fmt == 4 || (!byteDequant && fmt <= 1)) ? 1.0f : kPow2Neg[shft & 31]};
            outOff = (uint16_t)off;
            off += (mode == 0) ? 0u : (mode == 1) ? (size_t)directSz : (mode == 2) ? 1u : 2u;
        };

        uint8_t posCnt = (a & 1) ? 3 : 2, posFmt = (a >> 1) & 7;
        MakeAttr((lo >> 9) & 3, posCnt, posFmt, (a >> 4) & 31, (uint8_t)CoordSize(posFmt, posCnt), L.posOff, L.pos);

        uint8_t nrmMode = (lo >> 11) & 3, nrmCnt = ((a >> 9) & 1) ? 9 : 3, nrmFmt = (a >> 10) & 7;
        const uint8_t nrmIdxBytes = (((a >> 31) & 1) && nrmCnt == 9) ? 3u : 1u;
        const uint16_t nrmSz = (nrmMode == 0) ? 0u : (nrmMode == 1) ? (uint16_t)CoordSize(nrmFmt, nrmCnt)
                             : (uint16_t)(((nrmMode == 2) ? 1u : 2u) * nrmIdxBytes);
        L.nrmOff = nrmMode ? (uint16_t)off : 0xFFFFu;
        L.nrm = {nrmMode, nrmCnt, nrmFmt, (uint8_t)nrmSz, (uint8_t)((nrmFmt <= 1) ? 1u : (nrmFmt <= 3) ? 2u : 4u), 1.0f};
        off += nrmSz;

        uint8_t col0Fmt = (a >> 14) & 7;
        MakeAttr((lo >> 13) & 3, 4, col0Fmt, 0, (uint8_t)ColorSize(col0Fmt), L.col0Off, L.col0);

        uint8_t col1Mode = (lo >> 15) & 3, col1Fmt = (a >> 18) & 7;
        const uint16_t col1Sz = (col1Mode == 0) ? 0u : (col1Mode == 1) ? (uint16_t)ColorSize(col1Fmt) : (uint16_t)((col1Mode == 2) ? 1u : 2u);
        L.col1Off = col1Mode ? (uint16_t)off : 0xFFFFu;
        L.col1 = {col1Mode, 4, col1Fmt, (uint8_t)col1Sz, (uint8_t)((col1Fmt <= 1) ? 1u : (col1Fmt <= 3) ? 2u : 4u), 1.0f};
        off += col1Sz;

        for (int t = 0; t < 8; ++t) {
            uint8_t tMode = (hi >> (t * 2)) & 3;
            if (tMode == 0) { L.tex[t] = {}; L.texOff[t] = (uint16_t)off; continue; }
            uint8_t tCnt = 2, tFmt = 4, tShft = 0;
            switch (t) {
                case 0: tCnt = ((a >> 21) & 1) ? 2 : 1; tFmt = (a >> 22) & 7; tShft = (a >> 25) & 31; break;
                case 1: tCnt = ((b >> 0) & 1) ? 2 : 1;  tFmt = (b >> 1) & 7;  tShft = (b >> 4) & 31;  break;
                case 2: tCnt = ((b >> 9) & 1) ? 2 : 1;  tFmt = (b >> 10) & 7; tShft = (b >> 13) & 31; break;
                case 3: tCnt = ((b >> 18) & 1) ? 2 : 1; tFmt = (b >> 19) & 7; tShft = (b >> 22) & 31; break;
                case 4: tCnt = ((b >> 27) & 1) ? 2 : 1; tFmt = (b >> 28) & 7; tShft = c & 31;         break;
                case 5: tCnt = ((c >> 5) & 1) ? 2 : 1;  tFmt = (c >> 6) & 7;  tShft = (c >> 9) & 31;  break;
                case 6: tCnt = ((c >> 14) & 1) ? 2 : 1; tFmt = (c >> 15) & 7; tShft = (c >> 18) & 31; break;
                case 7: tCnt = ((c >> 23) & 1) ? 2 : 1; tFmt = (c >> 24) & 7; tShft = (c >> 27) & 31; break;
            }
            MakeAttr(tMode, tCnt, tFmt, tShft, (uint8_t)CoordSize(tFmt, tCnt), L.texOff[t], L.tex[t]);
        }
        L.byteSize = (uint16_t)off;
        L.dirty = false;
        return L;
    }

    size_t ComputeVertexByteSize(uint8_t vtxFmt) const {
        return GetVtxFmtLayout(vtxFmt).byteSize;
    }

    static WII_FORCEINLINE float ReadCompFast(const uint8_t* p, uint8_t fmt, float scale) {
        switch (fmt) {
            case 0: return (float)p[0] * scale;
            case 1: return (float)(int8_t)p[0] * scale;
            case 2: return (float)BE16(p) * scale;
            case 3: return (float)(int16_t)BE16(p) * scale;
            default: return BEFloat(p);
        }
    }

    static WII_FORCEINLINE void ReadColor(const uint8_t* p, uint8_t fmt, uint8_t out[4]) {
        switch (fmt) {
            case 0: { // RGB565
                uint16_t v = BE16(p);
                out[0] = (uint8_t)(((v >> 11) & 0x1F) * 255 / 31);
                out[1] = (uint8_t)(((v >> 5) & 0x3F) * 255 / 63);
                out[2] = (uint8_t)((v & 0x1F) * 255 / 31);
                out[3] = 255;
                break;
            }
            case 1: // RGB8
                out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = 255;
                break;
            case 2: // RGBX8
                out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = 255;
                break;
            case 3: { // RGBA4
                uint16_t v = BE16(p);
                out[0] = (uint8_t)(((v >> 12) & 0xF) * 17);
                out[1] = (uint8_t)(((v >> 8) & 0xF) * 17);
                out[2] = (uint8_t)(((v >> 4) & 0xF) * 17);
                out[3] = (uint8_t)((v & 0xF) * 17);
                break;
            }
            case 4: { // RGBA6
                uint32_t v = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
                out[0] = (uint8_t)(((v >> 18) & 0x3F) * 255 / 63);
                out[1] = (uint8_t)(((v >> 12) & 0x3F) * 255 / 63);
                out[2] = (uint8_t)(((v >> 6) & 0x3F) * 255 / 63);
                out[3] = (uint8_t)((v & 0x3F) * 255 / 63);
                break;
            }
            default: // RGBA8
                out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3];
                break;
        }
    }

    WII_FORCEINLINE const uint8_t* ResolveAttrPtr(const uint8_t* p, uint16_t off, const VtxAttrLayout& a, uint32_t arrIdx) const {
        if (a.mode == 1) return p + off;
        if (a.mode == 2) return GuestPtr(arrayBase[arrIdx] + (uint32_t)p[off] * arrayStride[arrIdx], a.sz);
        if (a.mode == 3) return GuestPtr(arrayBase[arrIdx] + (uint32_t)BE16(p + off) * arrayStride[arrIdx], a.sz);
        return nullptr;
    }

    static WII_FORCEINLINE float ReadNormalComp(const uint8_t* p, uint8_t fmt) {
        switch (fmt) {
            case 0: return (float)p[0] * (1.0f / 128.0f);
            case 1: return (float)(int8_t)p[0] * (1.0f / 64.0f);
            case 2: return (float)BE16(p) * (1.0f / 32768.0f);
            case 3: return (float)(int16_t)BE16(p) * (1.0f / 16384.0f);
            default: return BEFloat(p);
        }
    }

    // Hardware lighting: one XF color channel (Dolphin LightingShaderGen semantics).
    static void ComputeLightingChannel(const uint32_t* xf, uint32_t ctrl, uint32_t actrl,
                                       uint32_t ambReg, uint32_t matReg, const uint8_t base[4],
                                       const float n[3], const float pos[3], uint8_t out[4]) {
        auto Comp = [](uint32_t c, int k) -> uint8_t { return (uint8_t)(c >> (24 - 8 * k)); };
        int32_t mat[4];
        for (int k = 0; k < 3; ++k) mat[k] = (ctrl & 1u) ? base[k] : Comp(matReg, k);
        mat[3] = (actrl & 1u) ? base[3] : Comp(matReg, 3);
        int32_t lacc[4] = {255, 255, 255, 255};

        auto Ambient = [&](uint32_t c, uint32_t amb, int k) {
            if (!(c & 2u)) return;
            lacc[k] = (c & 0x40u) ? base[k] : Comp(amb, k);
        };
        for (int k = 0; k < 3; ++k) Ambient(ctrl, ambReg, k);
        Ambient(actrl, ambReg, 3);

        auto LightOne = [&](int i, uint32_t c, int alpha) {
            const uint32_t lmask = ((c >> 2) & 0xFu) | (((c >> 11) & 0xFu) << 4);
            if (!(c & 2u) || !(lmask & (1u << i))) return;
            const uint32_t* L = &xf[0x600 + 16 * i];
            const uint32_t lc = L[3];
            const uint8_t lit = (uint8_t)(lc >> (alpha ? 0 : 24));
            float dpos[3] = {WordAsFloat(L[10]), WordAsFloat(L[11]), WordAsFloat(L[12])};
            float ddir[3] = {WordAsFloat(L[13]), WordAsFloat(L[14]), WordAsFloat(L[15])};
            const float dl = std::sqrt(ddir[0] * ddir[0] + ddir[1] * ddir[1] + ddir[2] * ddir[2]);
            if (dl > 0.0f) { ddir[0] /= dl; ddir[1] /= dl; ddir[2] /= dl; }
            float ldir[3] = {dpos[0] - pos[0], dpos[1] - pos[1], dpos[2] - pos[2]};
            const float ll = std::sqrt(ldir[0] * ldir[0] + ldir[1] * ldir[1] + ldir[2] * ldir[2]);
            if (ll > 0.0f) { ldir[0] /= ll; ldir[1] /= ll; ldir[2] /= ll; }
            else { ldir[0] = n[0]; ldir[1] = n[1]; ldir[2] = n[2]; }
            const uint32_t attnfunc = (c >> 9) & 3u, diff = (c >> 7) & 3u;
            float attn = 1.0f;
            if (attnfunc == 2) {
                const float dn = n[0] * ldir[0] + n[1] * ldir[1] + n[2] * ldir[2];
                attn = (dn >= 0.0f) ? std::max(0.0f, n[0] * ddir[0] + n[1] * ddir[1] + n[2] * ddir[2]) : 0.0f;
                float ca[3] = {WordAsFloat(L[4]), WordAsFloat(L[5]), WordAsFloat(L[6])};
                float da[3] = {WordAsFloat(L[7]), WordAsFloat(L[8]), WordAsFloat(L[9])};
                if (diff != 0) {
                    const float dlen = std::sqrt(da[0] * da[0] + da[1] * da[1] + da[2] * da[2]);
                    if (dlen > 0.0f) { da[0] /= dlen; da[1] /= dlen; da[2] /= dlen; }
                }
                const float poly[3] = {1.0f, attn, attn * attn};
                const float den = da[0] * poly[0] + da[1] * poly[1] + da[2] * poly[2];
                attn = (std::abs(den) < 1e-20f) ? 0.0f : std::max(0.0f, ca[0] * poly[0] + ca[1] * poly[1] + ca[2] * poly[2]) / den;
            } else if (attnfunc == 3) {
                const float dist2 = ldir[0] * ldir[0] + ldir[1] * ldir[1] + ldir[2] * ldir[2];
                const float dist = std::sqrt(dist2);
                if (dist > 0.0f) { ldir[0] /= dist; ldir[1] /= dist; ldir[2] /= dist; }
                attn = std::max(0.0f, ldir[0] * ddir[0] + ldir[1] * ddir[1] + ldir[2] * ddir[2]);
                const float ca[3] = {WordAsFloat(L[4]), WordAsFloat(L[5]), WordAsFloat(L[6])};
                const float da[3] = {WordAsFloat(L[7]), WordAsFloat(L[8]), WordAsFloat(L[9])};
                const float den = da[0] + da[1] * dist + da[2] * dist2;
                attn = (std::abs(den) < 1e-20f) ? 0.0f : std::max(0.0f, ca[0] + ca[1] * attn + ca[2] * attn * attn) / den;
            }
            float f = attn;
            if (diff != 0) {
                float dn = ldir[0] * n[0] + ldir[1] * n[1] + ldir[2] * n[2];
                if (diff == 2) dn = std::max(0.0f, dn);
                f *= dn;
            }
            const int k = alpha ? 3 : 0;
            if (!alpha) {
                for (int ch = 0; ch < 3; ++ch) lacc[ch] += (int32_t)std::lround(f * (float)Comp(lc, ch));
            } else {
                lacc[3] += (int32_t)std::lround(f * (float)lit);
            }
        };
        for (int i = 0; i < 8; ++i) LightOne(i, ctrl, 0);
        for (int i = 0; i < 8; ++i) LightOne(i, actrl, 1);

        for (int k = 0; k < 4; ++k) {
            const int32_t l = std::clamp(lacc[k], 0, 255);
            out[k] = (uint8_t)std::clamp((mat[k] * (l + (l >> 7))) >> 8, 0, 255);
        }
    }

    WII_FORCEINLINE void DecodeTransformVertex(const uint8_t* p, const VtxFmtLayout& L, uint8_t usedTexGenLimit, RasterVertex& rv) const {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (const uint8_t* src = ResolveAttrPtr(p, L.posOff, L.pos, 0)) {
            const size_t step = L.pos.elemSz;
            px = ReadCompFast(src, L.pos.fmt, L.pos.scale);
            py = ReadCompFast(src + step, L.pos.fmt, L.pos.scale);
            if (L.pos.cnt == 3) pz = ReadCompFast(src + step * 2, L.pos.fmt, L.pos.scale);
        }

        const uint8_t posMtxIdx = (L.posMtxOff != 0xFFFFu) ? (p[L.posMtxOff] & 0x3F) : curPosMtxIdx;
        const uint32_t mBase = (uint32_t)posMtxIdx * 4;
        float ex = px, ey = py, ez = pz;
        if (mBase + 12 <= 0x1000) {
            ex = WordAsFloat(xfMem[mBase + 0]) * px + WordAsFloat(xfMem[mBase + 1]) * py + WordAsFloat(xfMem[mBase + 2]) * pz + WordAsFloat(xfMem[mBase + 3]);
            ey = WordAsFloat(xfMem[mBase + 4]) * px + WordAsFloat(xfMem[mBase + 5]) * py + WordAsFloat(xfMem[mBase + 6]) * pz + WordAsFloat(xfMem[mBase + 7]);
            ez = WordAsFloat(xfMem[mBase + 8]) * px + WordAsFloat(xfMem[mBase + 9]) * py + WordAsFloat(xfMem[mBase + 10]) * pz + WordAsFloat(xfMem[mBase + 11]);
        }

        float cx, cy, cz, cw;
        if (projType == 0) {
            cx = projParams[0] * ex + projParams[1] * ez;
            cy = projParams[2] * ey + projParams[3] * ez;
            cz = projParams[4] * ez + projParams[5];
            cw = -ez;
        } else {
            cx = projParams[0] * ex + projParams[1];
            cy = projParams[2] * ey + projParams[3];
            cz = projParams[4] * ez + projParams[5];
            cw = 1.0f;
        }

        if (std::abs(cw) < 1e-6f) cw = (cw >= 0) ? 1e-6f : -1e-6f;
        rv.invW = 1.0f / cw;
        const float iscale = (float)internalScale;
        rv.sx = ((vpOffX - 342.0f) + (cx * rv.invW) * vpHalfW) * iscale;
        rv.sy = ((vpOffY - 342.0f) + (cy * rv.invW) * vpHalfH) * iscale;
        rv.sz = vpOffZ + (cz * rv.invW) * vpZRange;

        float n[3] = {0.0f, 0.0f, 1.0f};
        if (L.nrmOff != 0xFFFFu) {
            const uint8_t* src = nullptr;
            if (L.nrm.mode == 1) src = p + L.nrmOff;
            else if (L.nrm.mode == 2) src = GuestPtr(arrayBase[1] + (uint32_t)p[L.nrmOff] * arrayStride[1], (size_t)L.nrm.elemSz * 3);
            else if (L.nrm.mode == 3) src = GuestPtr(arrayBase[1] + (uint32_t)BE16(p + L.nrmOff) * arrayStride[1], (size_t)L.nrm.elemSz * 3);
            if (src) {
                n[0] = ReadNormalComp(src, L.nrm.fmt);
                n[1] = ReadNormalComp(src + L.nrm.elemSz, L.nrm.fmt);
                n[2] = ReadNormalComp(src + L.nrm.elemSz * 2, L.nrm.fmt);
            }
        }
        const uint32_t nb = 0x400u + 3u * (posMtxIdx & 31);
        if (nb + 9 <= 0x1000) {
            const float r0 = WordAsFloat(xfMem[nb + 0]), r1 = WordAsFloat(xfMem[nb + 1]), r2 = WordAsFloat(xfMem[nb + 2]);
            const float r3 = WordAsFloat(xfMem[nb + 3]), r4 = WordAsFloat(xfMem[nb + 4]), r5 = WordAsFloat(xfMem[nb + 5]);
            const float r6 = WordAsFloat(xfMem[nb + 6]), r7 = WordAsFloat(xfMem[nb + 7]), r8 = WordAsFloat(xfMem[nb + 8]);
            const float nx = r0 * n[0] + r1 * n[1] + r2 * n[2];
            const float ny = r3 * n[0] + r4 * n[1] + r5 * n[2];
            const float nz = r6 * n[0] + r7 * n[1] + r8 * n[2];
            const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (nl > 1e-12f) { n[0] = nx / nl; n[1] = ny / nl; n[2] = nz / nl; }
            else { n[0] = nx; n[1] = ny; n[2] = nz; }
        }

        uint8_t base0[4] = {255, 255, 255, 255};
        uint8_t base1[4] = {255, 255, 255, 255};
        const bool hasCol0 = L.col0.mode != 0, hasCol1 = L.col1.mode != 0;
        if (hasCol0) {
            if (const uint8_t* src = ResolveAttrPtr(p, L.col0Off, L.col0, 2)) ReadColor(src, L.col0.fmt, base0);
        } else if (hasCol1) {
            if (const uint8_t* src = ResolveAttrPtr(p, L.col1Off, L.col1, 3)) ReadColor(src, L.col1.fmt, base0);
        }
        if (hasCol0 && hasCol1) {
            if (const uint8_t* src = ResolveAttrPtr(p, L.col1Off, L.col1, 3)) ReadColor(src, L.col1.fmt, base1);
        }
        const float wp[3] = {ex, ey, ez};
        ComputeLightingChannel(xfMem, xfColorChan[0], xfColorChan[2], xfAmbColor[0], xfMatColor[0], base0, n, wp, rv.c);
        ComputeLightingChannel(xfMem, xfColorChan[1], xfColorChan[3], xfAmbColor[1], xfMatColor[1], base1, n, wp, rv.c1);
        if (numColorChans == 0) {
            std::memset(rv.c, 0, 4); std::memset(rv.c1, 0, 4);
        } else if (numColorChans == 1) {
            std::memset(rv.c1, 0, 4);
        }

        for (uint8_t t = 0; t < usedTexGenLimit; ++t) {
            const uint32_t srcRow = (xfTexGen[t] >> 7) & 0x1F;
            float s0 = 0.0f, t0 = 0.0f, r0 = 1.0f;
            if (srcRow == 0) {
                s0 = px; t0 = py; r0 = pz;
            } else if (srcRow >= 5 && srcRow <= 12) {
                const uint32_t idx = srcRow - 5;
                if (const uint8_t* tsrc = ResolveAttrPtr(p, L.texOff[idx], L.tex[idx], 4 + idx)) {
                    const size_t step = L.tex[idx].elemSz;
                    s0 = ReadCompFast(tsrc, L.tex[idx].fmt, L.tex[idx].scale);
                    if (L.tex[idx].cnt == 2) t0 = ReadCompFast(tsrc + step, L.tex[idx].fmt, L.tex[idx].scale);
                }
            }
            const uint8_t tm = (L.texMtxOff[t] != 0xFFFFu) ? (p[L.texMtxOff[t]] & 0x3F) : curTexMtxIdx[t];
            const uint32_t tb = (uint32_t)tm * 4;
            if (tm != 60 && tb + 12 <= 0x1000) {
                rv.u[t] = WordAsFloat(xfMem[tb + 0]) * s0 + WordAsFloat(xfMem[tb + 1]) * t0 + WordAsFloat(xfMem[tb + 2]) * r0 + WordAsFloat(xfMem[tb + 3]);
                rv.v[t] = WordAsFloat(xfMem[tb + 4]) * s0 + WordAsFloat(xfMem[tb + 5]) * t0 + WordAsFloat(xfMem[tb + 6]) * r0 + WordAsFloat(xfMem[tb + 7]);
            } else {
                rv.u[t] = s0;
                rv.v[t] = t0;
            }
        }
    }

    void EmitDrawPrimitive(uint8_t primType, uint8_t vtxFmt, uint16_t vtxCount, const uint8_t* data) {
        const VtxFmtLayout& L = GetVtxFmtLayout(vtxFmt);
        if (L.byteSize == 0) return;
        uint8_t usedTexGenLimit = 0;
        const uint8_t nTev = std::min<uint8_t>(activeTevStages, 16);
        const uint8_t nInd = std::min<uint8_t>(numIndStages, 4);
        for (uint8_t s = 0; s < nTev; ++s) {
            if ((tevStages[s].texEnable || (nInd > 0 && StageUsesIndirect(tevStages[s]))) && tevStages[s].texCoord < numTexGens) {
                usedTexGenLimit = std::max<uint8_t>(usedTexGenLimit, (uint8_t)(tevStages[s].texCoord + 1));
            }
        }
        for (uint8_t b = 0; b < nInd; ++b) {
            if (indStages[b].texCoord < numTexGens) {
                usedTexGenLimit = std::max<uint8_t>(usedTexGenLimit, (uint8_t)(indStages[b].texCoord + 1));
            }
        }
        usedTexGenLimit = std::min<uint8_t>(usedTexGenLimit, 8);

        tvScratch.resize(vtxCount);
        const uint8_t* cur = data;
        for (uint16_t i = 0; i < vtxCount; ++i, cur += L.byteSize) {
            DecodeTransformVertex(cur, L, usedTexGenLimit, tvScratch[i]);
        }

        if (primType == 0x80 || primType == 0x88) { // Quads
            for (size_t i = 0; i + 3 < tvScratch.size(); i += 4) {
                QueueTriangle(tvScratch[i], tvScratch[i + 1], tvScratch[i + 2]);
                QueueTriangle(tvScratch[i], tvScratch[i + 2], tvScratch[i + 3]);
            }
        } else if (primType == 0x90) { // Triangles
            for (size_t i = 0; i + 2 < tvScratch.size(); i += 3) {
                QueueTriangle(tvScratch[i], tvScratch[i + 1], tvScratch[i + 2]);
            }
        } else if (primType == 0x98) { // TriangleStrip
            for (size_t i = 0; i + 2 < tvScratch.size(); ++i) {
                if ((i & 1) == 0) QueueTriangle(tvScratch[i], tvScratch[i + 1], tvScratch[i + 2]);
                else              QueueTriangle(tvScratch[i + 1], tvScratch[i], tvScratch[i + 2]);
            }
        } else if (primType == 0xA0) { // TriangleFan
            for (size_t i = 1; i + 1 < tvScratch.size(); ++i) {
                QueueTriangle(tvScratch[0], tvScratch[i], tvScratch[i + 1]);
            }
        } else if (primType == 0xA8) { // Lines
            for (size_t i = 0; i + 1 < tvScratch.size(); i += 2) {
                RasterizeLine(tvScratch[i], tvScratch[i + 1]);
            }
        } else if (primType == 0xB0) { // LineStrip
            for (size_t i = 0; i + 1 < tvScratch.size(); ++i) {
                RasterizeLine(tvScratch[i], tvScratch[i + 1]);
            }
        } else if (primType == 0xB8) { // Points
            for (const auto& p : tvScratch) RasterizeLine(p, p);
        }
    }

    static inline uint32_t ComputeTextureByteLen(uint32_t fmt, uint32_t w, uint32_t h) {
        switch (fmt) {
            case 0x0: case 0x8: case 0xE: // I4, CI4, CMPR (8x8 tiles, 32B/tile)
                return ((w + 7) >> 3) * ((h + 7) >> 3) * 32u;
            case 0x1: case 0x2: case 0x9: // I8, IA4, CI8 (8x4 tiles, 32B/tile)
                return ((w + 7) >> 3) * ((h + 3) >> 2) * 32u;
            case 0x3: case 0x4: case 0x5: case 0xA: // IA8, RGB565, RGB5A3, CI14X2 (4x4 tiles, 32B/tile)
                return ((w + 3) >> 2) * ((h + 3) >> 2) * 32u;
            case 0x6: // RGBA8 (4x4 tiles, 64B/tile)
                return ((w + 3) >> 2) * ((h + 3) >> 2) * 64u;
            default:
                return 0u;
        }
    }

    static WII_FORCEINLINE uint32_t IntLog2U32(uint32_t v) {
        uint32_t r = 0;
        while ((v >>= 1) != 0) ++r;
        return r;
    }

    const CachedTexture& GetDecodedTexture(uint8_t mapId) {
        const auto& ts = textures[mapId & 7];
        uint32_t w = std::max<uint32_t>(1, ts.width);
        uint32_t h = std::max<uint32_t>(1, ts.height);
        uint32_t byteLen = ComputeTextureByteLen(ts.format, w, h);
        bool isPaletted = (ts.format == 0x8 || ts.format == 0x9);

        uint64_t tlutSig = 0;
        if (isPaletted) {
            uint32_t cnt = (ts.format == 0x8) ? 16u : 256u;
            uint64_t h64 = 14695981039346656037ULL ^ ((uint64_t)ts.tlutFmt << 56);
            for (uint32_t i = 0; i < cnt; ++i) {
                uint32_t tidx = (ts.tmemOffset + i) & 0x3FFFu;
                h64 = (h64 ^ tmemTlut[tidx]) * 1099511628211ULL;
            }
            tlutSig = h64;
        }

        uint64_t key = 14695981039346656037ULL;
        auto MixKey = [&](uint64_t v) { key ^= v; key *= 1099511628211ULL; };
        MixKey(ts.addr); MixKey(ts.format); MixKey(w); MixKey(h); MixKey(ts.tmemOffset);
        MixKey(ts.mipmapFilter); MixKey(ts.minLod); MixKey(ts.maxLod);
        if (isPaletted) { MixKey(ts.tlutFmt); MixKey(tlutSig); }

        const uint8_t* src = (byteLen > 0) ? GuestPtr(ts.addr, byteLen) : nullptr;
        uint32_t sig0 = 0, sigMid = 0, sigEnd = 0;
        if (src && byteLen >= 4) {
            std::memcpy(&sig0, src, 4);
            std::memcpy(&sigMid, src + (byteLen >> 1), 4);
            std::memcpy(&sigEnd, src + byteLen - 4, 4);
        }

        struct MipDesc {
            uint32_t width = 0, height = 0, offset = 0, byteLen = 0;
            uint32_t sig0 = 0, sigMid = 0, sigEnd = 0;
            const uint8_t* src = nullptr;
        };
        std::vector<MipDesc> mipDescs;
        if (ts.mipmapFilter != 0) {
            // TX_SETMODE1.max_lod is s28.4; a mip level exists for every 0x10 units.
            // Mirrors Dolphin TextureInfo's raw/limited mip count, with the last level at 1x1.
            const uint32_t rawMipCount = ((uint32_t)ts.maxLod + 0xFu) / 0x10u;
            const uint32_t limitedMipCount =
                std::min<uint32_t>(IntLog2U32(std::max(w, h)) + 1u, rawMipCount + 1u) - 1u;
            uint64_t off64 = byteLen;
            for (uint32_t level = 1; level <= limitedMipCount; ++level) {
                const uint32_t mw = std::max<uint32_t>(w >> level, 1u);
                const uint32_t mh = std::max<uint32_t>(h >> level, 1u);
                const uint32_t ml = ComputeTextureByteLen(ts.format, mw, mh);
                if (ml == 0) break;
                if (off64 + ml > 0xFFFFFFFFull) break;
                const uint32_t off = (uint32_t)off64;
                if ((uint64_t)ts.addr + off > 0xFFFFFFFFull) break;
                const uint8_t* msrc = GuestPtr(ts.addr + off, ml);
                if (!msrc) break;
                MipDesc md;
                md.width = mw; md.height = mh; md.offset = off; md.byteLen = ml; md.src = msrc;
                if (ml >= 4) {
                    std::memcpy(&md.sig0, msrc, 4);
                    std::memcpy(&md.sigMid, msrc + (ml >> 1), 4);
                    std::memcpy(&md.sigEnd, msrc + ml - 4, 4);
                }
                mipDescs.push_back(md);
                off64 += ml;
            }
        }

        auto it = texCache.find(key);
        if (it != texCache.end()) {
            const CachedTexture* c = it->second.get();
            bool match = (c->addr == ts.addr && c->width == w && c->height == h && c->byteLen == byteLen &&
                          c->sig0 == sig0 && c->sigMid == sigMid && c->sigEnd == sigEnd &&
                          c->mipmapFilter == ts.mipmapFilter && c->minLod == ts.minLod && c->maxLod == ts.maxLod &&
                          c->mips.size() == mipDescs.size() &&
                          (!isPaletted || (c->tlutSig == tlutSig && c->tlutFmt == (uint8_t)ts.tlutFmt)));
            if (match) {
                for (size_t i = 0; i < mipDescs.size(); ++i) {
                    const auto& cm = c->mips[i];
                    const auto& md = mipDescs[i];
                    if (cm.width != md.width || cm.height != md.height || cm.offset != md.offset ||
                        cm.byteLen != md.byteLen || cm.sig0 != md.sig0 || cm.sigMid != md.sigMid ||
                        cm.sigEnd != md.sigEnd) {
                        match = false;
                        break;
                    }
                }
            }
            if (match) {
                g_Prof.texHits++;
                return *c;
            }
            if (!pendingTris.empty()) FlushRasterBatch();
        }

        g_Prof.texMisses++;
        uint64_t gt0 = ProfUs();

        auto ctPtr = std::make_unique<CachedTexture>();
        CachedTexture& ct = *ctPtr;
        ct.width = w;
        ct.height = h;
        ct.addr = ts.addr;
        ct.byteLen = byteLen;
        ct.sig0 = sig0;
        ct.sigMid = sigMid;
        ct.sigEnd = sigEnd;
        ct.tlutSig = tlutSig;
        ct.tlutFmt = (uint8_t)ts.tlutFmt;
        ct.mipmapFilter = ts.mipmapFilter;
        ct.minLod = ts.minLod;
        ct.maxLod = ts.maxLod;

        auto DecodeTlutColor = [&](uint16_t raw) -> uint32_t {
            if (ts.tlutFmt == 0) { // IA8
                uint8_t a = raw >> 8, i = raw & 0xFF;
                return (i) | (i << 8) | (i << 16) | ((uint32_t)a << 24);
            } else if (ts.tlutFmt == 1) { // RGB565
                uint8_t r = (uint8_t)(((raw >> 11) & 0x1F) * 255 / 31);
                uint8_t g = (uint8_t)(((raw >> 5) & 0x3F) * 255 / 63);
                uint8_t b = (uint8_t)((raw & 0x1F) * 255 / 31);
                return r | (g << 8) | (b << 16) | 0xFF000000u;
            } else { // RGB5A3
                if (raw & 0x8000) {
                    uint8_t r = (uint8_t)(((raw >> 10) & 0x1F) * 255 / 31);
                    uint8_t g = (uint8_t)(((raw >> 5) & 0x1F) * 255 / 31);
                    uint8_t b = (uint8_t)((raw & 0x1F) * 255 / 31);
                    return r | (g << 8) | (b << 16) | 0xFF000000u;
                } else {
                    uint8_t a = (uint8_t)(((raw >> 12) & 7) * 255 / 7);
                    uint8_t r = (uint8_t)(((raw >> 8) & 0xF) * 17);
                    uint8_t g = (uint8_t)(((raw >> 4) & 0xF) * 17);
                    uint8_t b = (uint8_t)((raw & 0xF) * 17);
                    return r | (g << 8) | (b << 16) | ((uint32_t)a << 24);
                }
            }
        };

        auto DecodeLevel = [&](const uint8_t* lsrc, uint32_t lw, uint32_t lh, std::vector<uint32_t>& out) {
            out.assign((size_t)lw * lh, 0xFFFFFFFFu);
        switch (ts.format) {
            case 0x0: { // I4 (8x8)
                uint32_t bw = (lw + 7) / 8, bh = (lh + 7) / 8;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 32);
                        for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) {
                            uint32_t px = tx * 8 + x, py = ty * 8 + y;
                            if (px >= lw || py >= lh) continue;
                            uint8_t b = tile[y * 4 + (x >> 1)];
                            uint8_t v = ((x & 1) ? (b & 0xF) : (b >> 4)) * 17;
                            out[py * lw + px] = v | (v << 8) | (v << 16) | ((uint32_t)v << 24);
                        }
                    }
                }
                break;
            }
            case 0x1: case 0x2: { // I8 / IA4 (8x4)
                uint32_t bw = (lw + 7) / 8, bh = (lh + 3) / 4;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 32);
                        for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 8; ++x) {
                            uint32_t px = tx * 8 + x, py = ty * 4 + y;
                            if (px >= lw || py >= lh) continue;
                            uint8_t v = tile[y * 8 + x];
                            if (ts.format == 0x1) {
                                out[py * lw + px] = v | (v << 8) | (v << 16) | ((uint32_t)v << 24);
                            } else {
                                uint8_t a = (v >> 4) * 17, c = (v & 0xF) * 17;
                                out[py * lw + px] = c | (c << 8) | (c << 16) | ((uint32_t)a << 24);
                            }
                        }
                    }
                }
                break;
            }
            case 0x3: case 0x4: case 0x5: { // IA8 / RGB565 / RGB5A3 (4x4, 16bpp)
                uint32_t bw = (lw + 3) / 4, bh = (lh + 3) / 4;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 32);
                        for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 4; ++x) {
                            uint32_t px = tx * 4 + x, py = ty * 4 + y;
                            if (px >= lw || py >= lh) continue;
                            uint16_t raw = BE16(tile + (y * 4 + x) * 2);
                            if (ts.format == 0x3) {
                                uint8_t a = raw >> 8, c = raw & 0xFF;
                                out[py * lw + px] = c | (c << 8) | (c << 16) | ((uint32_t)a << 24);
                            } else if (ts.format == 0x4) {
                                uint8_t r = (uint8_t)(((raw >> 11) & 0x1F) * 255 / 31);
                                uint8_t g = (uint8_t)(((raw >> 5) & 0x3F) * 255 / 63);
                                uint8_t b = (uint8_t)((raw & 0x1F) * 255 / 31);
                                out[py * lw + px] = r | (g << 8) | (b << 16) | 0xFF000000u;
                            } else {
                                if (raw & 0x8000) {
                                    uint8_t r = (uint8_t)(((raw >> 10) & 0x1F) * 255 / 31);
                                    uint8_t g = (uint8_t)(((raw >> 5) & 0x1F) * 255 / 31);
                                    uint8_t b = (uint8_t)((raw & 0x1F) * 255 / 31);
                                    out[py * lw + px] = r | (g << 8) | (b << 16) | 0xFF000000u;
                                } else {
                                    uint8_t a = (uint8_t)(((raw >> 12) & 7) * 255 / 7);
                                    uint8_t r = (uint8_t)(((raw >> 8) & 0xF) * 17);
                                    uint8_t g = (uint8_t)(((raw >> 4) & 0xF) * 17);
                                    uint8_t b = (uint8_t)((raw & 0xF) * 17);
                                    out[py * lw + px] = r | (g << 8) | (b << 16) | ((uint32_t)a << 24);
                                }
                            }
                        }
                    }
                }
                break;
            }
            case 0x6: { // RGBA8 (4x4, 64 bytes/tile: 32B AR + 32B GB)
                uint32_t bw = (lw + 3) / 4, bh = (lh + 3) / 4;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 64);
                        for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 4; ++x) {
                            uint32_t px = tx * 4 + x, py = ty * 4 + y;
                            if (px >= lw || py >= lh) continue;
                            uint32_t idx = (y * 4 + x) * 2;
                            uint8_t a = tile[idx], r = tile[idx + 1];
                            uint8_t g = tile[32 + idx], b = tile[32 + idx + 1];
                            out[py * lw + px] = r | (g << 8) | (b << 16) | ((uint32_t)a << 24);
                        }
                    }
                }
                break;
            }
            case 0x8: { // CI4 (8x8)
                uint32_t bw = (lw + 7) / 8, bh = (lh + 7) / 8;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 32);
                        for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) {
                            uint32_t px = tx * 8 + x, py = ty * 8 + y;
                            if (px >= lw || py >= lh) continue;
                            uint8_t b = tile[y * 4 + (x >> 1)];
                            uint8_t ci = (x & 1) ? (b & 0xF) : (b >> 4);
                            uint32_t tIdx = (ts.tmemOffset + ci) & 0x3FFF;
                            out[py * lw + px] = DecodeTlutColor(tmemTlut[tIdx]);
                        }
                    }
                }
                break;
            }
            case 0x9: { // CI8 (8x4)
                uint32_t bw = (lw + 7) / 8, bh = (lh + 3) / 4;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 32);
                        for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 8; ++x) {
                            uint32_t px = tx * 8 + x, py = ty * 4 + y;
                            if (px >= lw || py >= lh) continue;
                            uint8_t ci = tile[y * 8 + x];
                            uint32_t tIdx = (ts.tmemOffset + ci) & 0x3FFF;
                            out[py * lw + px] = DecodeTlutColor(tmemTlut[tIdx]);
                        }
                    }
                }
                break;
            }
            case 0xE: { // CMPR (8x8 tiles = 2x2 sub-blocks DXT1 4x4)
                uint32_t bw = (lw + 7) / 8, bh = (lh + 7) / 8;
                if (lsrc) {
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        const uint8_t* tile = lsrc + ((ty * bw + tx) * 32);
                        for (uint32_t sb = 0; sb < 4; ++sb) {
                            const uint8_t* blk = tile + sb * 8;
                            uint16_t c0 = BE16(blk), c1 = BE16(blk + 2);
                            uint32_t bits = BE32(blk + 4);
                            uint8_t pal[4][4];
                            auto Exp565 = [](uint16_t c, uint8_t out[4]) {
                                out[0] = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
                                out[1] = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
                                out[2] = (uint8_t)((c & 0x1F) * 255 / 31);
                                out[3] = 255;
                            };
                            Exp565(c0, pal[0]); Exp565(c1, pal[1]);
                            if (c0 > c1) {
                                for (int k = 0; k < 3; ++k) {
                                    pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
                                    pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
                                }
                                pal[2][3] = 255; pal[3][3] = 255;
                            } else {
                                for (int k = 0; k < 3; ++k) pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
                                pal[2][3] = 255;
                                pal[3][0] = pal[3][1] = pal[3][2] = pal[3][3] = 0;
                            }
                            uint32_t bx = (sb & 1) * 4, by = (sb >> 1) * 4;
                            for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 4; ++x) {
                                uint32_t px = tx * 8 + bx + x, py = ty * 8 + by + y;
                                if (px >= lw || py >= lh) continue;
                                uint32_t idx = (bits >> (30 - (y * 4 + x) * 2)) & 3;
                                out[py * lw + px] = pal[idx][0] | (pal[idx][1] << 8) | (pal[idx][2] << 16) | ((uint32_t)pal[idx][3] << 24);
                            }
                        }
                    }
                }
                break;
            }
            default:
                break;
        }
        };

        DecodeLevel(src, w, h, ct.rgba);
        ct.mips.reserve(mipDescs.size());
        for (const auto& md : mipDescs) {
            CachedMipLevel ml;
            ml.width = md.width;
            ml.height = md.height;
            ml.offset = md.offset;
            ml.byteLen = md.byteLen;
            ml.sig0 = md.sig0;
            ml.sigMid = md.sigMid;
            ml.sigEnd = md.sigEnd;
            DecodeLevel(md.src, md.width, md.height, ml.rgba);
            ct.mips.push_back(std::move(ml));
        }
        const CachedTexture* res = ctPtr.get();
        texCache[key] = std::move(ctPtr);
        g_Prof.usGxTex += ProfUs() - gt0;
        return *res;
    }

    static WII_FORCEINLINE int32_t FastFloor(float x) {
        if (!(x >= -1e7f && x <= 1e7f)) {
            return (int32_t)std::floor(std::isfinite(x) ? std::clamp(x, -1e7f, 1e7f) : 0.0f);
        }
        int32_t i = (int32_t)x;
        return i - (int32_t)(x < (float)i);
    }

    static WII_FORCEINLINE int32_t WrapCoordFast(int32_t c, int32_t dim, uint32_t wrap) {
        if (dim <= 1) return 0;
        if (wrap == 0) return (c < 0) ? 0 : (c >= dim ? dim - 1 : c);
        if ((dim & (dim - 1)) == 0) {
            if (wrap == 1) return c & (dim - 1);
            int32_t p = c & ((dim << 1) - 1);
            return (p < dim) ? p : ((dim << 1) - 1 - p);
        }
        if (wrap == 1) {
            int32_t r = c % dim;
            return (r < 0) ? (r + dim) : r;
        }
        int32_t p = c % (dim * 2);
        if (p < 0) p += dim * 2;
        return (p < dim) ? p : (dim * 2 - 1 - p);
    }

    static WII_FORCEINLINE uint32_t SampleCachedTextureFast(const CachedTexture& tex, uint32_t wrapS, uint32_t wrapT, float u, float v) {
        int32_t tx = WrapCoordFast(FastFloor(u * (float)tex.width), (int32_t)tex.width, wrapS);
        int32_t ty = WrapCoordFast(FastFloor(v * (float)tex.height), (int32_t)tex.height, wrapT);
        return tex.rgba[(size_t)ty * tex.width + tx];
    }

public:
    // 4-tap bilinear fetch from 16.16 texel coordinates (u,v scaled by width/height).
    // Used for mipmapFilter == None (mag/min linear filters level 0) and for legacy
    // non-mip raster paths; mip-enabled textures go through SampleTextureDeriv/SampleMipFp.
    static WII_FORCEINLINE uint32_t SampleBilinearFp(const uint32_t* rgba, int32_t w, int32_t h,
                                                     uint32_t wrapS, uint32_t wrapT,
                                                     int64_t fpU, int64_t fpV) {
        // Hardware samples texel centres at (i + 0.5) / size: shift by half a texel.
        const int64_t su = fpU - 32768, sv = fpV - 32768;
        const int32_t xr = (int32_t)(su >> 16), yr = (int32_t)(sv >> 16);
        const int32_t fx = (int32_t)((su >> 8) & 0xFF), fy = (int32_t)((sv >> 8) & 0xFF);
        const int32_t x0 = WrapCoordFast(xr, w, wrapS), x1 = WrapCoordFast(xr + 1, w, wrapS);
        const int32_t y0 = WrapCoordFast(yr, h, wrapT), y1 = WrapCoordFast(yr + 1, h, wrapT);
        const size_t r0 = (size_t)y0 * (size_t)w, r1 = (size_t)y1 * (size_t)w;
        const uint32_t t00 = rgba[r0 + (size_t)x0], t10 = rgba[r0 + (size_t)x1];
        const uint32_t t01 = rgba[r1 + (size_t)x0], t11 = rgba[r1 + (size_t)x1];
        const int32_t w00 = (256 - fx) * (256 - fy), w10 = fx * (256 - fy);
        const int32_t w01 = (256 - fx) * fy,         w11 = fx * fy;
        // Separate two channels by 32 bits. Their weighted sums fit in 24 bits.
        const auto pair = [](uint32_t t) -> uint64_t {
            return ((uint64_t)(t & 0xFF00u) << 24) | (t & 0xFFu);
        };
        const uint64_t rg = pair(t00) * w00 + pair(t10) * w10 +
                            pair(t01) * w01 + pair(t11) * w11 +
                            ((uint64_t)0x8000 << 32) + 0x8000;
        const uint32_t b = ((t00 >> 16) & 0xFFu) * w00 + ((t10 >> 16) & 0xFFu) * w10 +
                           ((t01 >> 16) & 0xFFu) * w01 + ((t11 >> 16) & 0xFFu) * w11;
        return 0xFF000000u | (uint32_t)((rg >> 16) & 0xFFu) |
               (uint32_t)((rg >> 40) & 0xFF00u) | (((b + 32768u) >> 16) << 16);
    }

    // Hardware wrap rules used by the fixed-point mip sampler (Dolphin software sampler):
    // repeat/mirror are power-of-two logical masks, invalid wrap mode 3 behaves as clamp.
    static WII_FORCEINLINE int32_t WrapCoordHw(int32_t c, int32_t dim, uint32_t wrap) {
        if (dim <= 1) return 0;
        if (wrap == 1) return c & (dim - 1);
        if (wrap == 2) {
            if ((c & dim) != 0) c = ~c;
            return c & (dim - 1);
        }
        return (c < 0) ? 0 : (c >= dim ? dim - 1 : c);
    }

    // Dolphin software renderer approximation of log2(f) in s28.4 (16 * log2).
    // Zero/non-finite inputs map to -2032 so the LOD clamp falls back to min_lod.
    static WII_FORCEINLINE int32_t FixedLog2S28_4(float f) {
        if (!(f > 0.0f) || !std::isfinite(f)) return -2032;
        uint32_t x = 0;
        std::memcpy(&x, &f, sizeof(x));
        const int32_t logInt = (int32_t)((x & 0x7F800000u) >> 19) - 2032;
        const int32_t logFract = (int32_t)((x & 0x007FFFFFu) >> 19);
        return logInt + logFract;
    }

    // LOD selection matching Dolphin software CalculateLOD. Derivatives are normalized
    // screen-space UV derivatives; the engine does not decode BP 0x30-0x3F TCG texture
    // coordinate scale registers, so the hardware auto scale (= texture size) is assumed
    // to map normalized [0,1] UVs into level-0 texel space.
    static WII_FORCEINLINE void CalculateLod(const GXTextureState& tx, uint32_t texW, uint32_t texH,
                                             float duDx, float duDy, float dvDx, float dvDy,
                                             int32_t& lodOut, bool& linearOut) {
        const float dudx = std::abs(duDx * (float)texW);
        const float dvdx = std::abs(dvDx * (float)texH);
        const float dudy = std::abs(duDy * (float)texW);
        const float dvdy = std::abs(dvDy * (float)texH);
        float sDelta, tDelta;
        if (tx.diagLod) {
            sDelta = dudx + dudy;
            tDelta = dvdx + dvdy;
        } else {
            sDelta = std::max(dudx, dudy);
            tDelta = std::max(dvdx, dvdy);
        }
        int32_t lod = FixedLog2S28_4(std::max(sDelta, tDelta));
        // Dolphin software uses bias >> 1 (LOD is S28.4, bias is S2.5).
        lod += ((int32_t)tx.lodBias >> 1);
        linearOut = ((lod > 0 && tx.minFilter == 1) || (lod <= 0 && tx.magFilter == 1));
        // Hardware testing: clamp is unconditional regardless of lod_clamp; max-before-min
        // order matters when min_lod > max_lod.
        if (lod > (int32_t)tx.maxLod) lod = (int32_t)tx.maxLod;
        else if (lod < (int32_t)tx.minLod) lod = (int32_t)tx.minLod;
        lodOut = lod;
    }

    // Convert a normalized texture coordinate to S17.7 fixed point (texel * 128),
    // truncating toward zero like Dolphin's hardware/software conversion. The clamp
    // keeps subsequent shifts/subtractions inside int32.
    static WII_FORCEINLINE int32_t NormToS17_7(float uv, uint32_t dim) {
        const double v = (double)uv * (double)dim * 128.0;
        if (!(v == v)) return 0;
        if (v >= 268435456.0) return 268435456;
        if (v <= -268435456.0) return -268435456;
        return (int32_t)v;
    }

    // Convert a normalized texture coordinate to 16.16 fixed point for SampleBilinearFp.
    static WII_FORCEINLINE int64_t NormTo16_16(float uv, uint32_t dim) {
        const double v = (double)uv * (double)dim * 65536.0;
        if (!(v == v)) return 0;
        if (v >= 1.0e14) return 100000000000000LL;
        if (v <= -1.0e14) return -100000000000000LL;
        return FastRoundI64(v);
    }

    // Sample one decoded mip level from S17.7 texel coordinates. Level 0 lives in
    // CachedTexture::rgba; levels >= 1 live in CachedTexture::mips (clamped to the last
    // decoded level). `linear` selects Dolphin's 4-tap bilinear fetch with >>14 truncation.
    static WII_FORCEINLINE uint32_t SampleMipLevelFp(const CachedTexture& tex, int32_t level,
                                                     int32_t s, int32_t t, bool linear,
                                                     uint32_t wrapS, uint32_t wrapT) {
        int32_t effLevel = level;
        if (effLevel < 0) effLevel = 0;
        const int32_t maxLevel = (int32_t)tex.mips.size();
        if (effLevel > maxLevel) effLevel = maxLevel;
        const std::vector<uint32_t>* pixels = &tex.rgba;
        int32_t w = (int32_t)tex.width, h = (int32_t)tex.height;
        if (effLevel > 0) {
            const auto& m = tex.mips[(size_t)effLevel - 1];
            pixels = &m.rgba;
            w = (int32_t)m.width;
            h = (int32_t)m.height;
        }
        if (pixels->empty() || w <= 0 || h <= 0) return 0xFFFFFFFFu;
        const uint32_t* rgba = pixels->data();
        s >>= effLevel;
        t >>= effLevel;
        if (linear) {
            s -= 64;
            t -= 64;
            const int32_t imageS = s >> 7, imageT = t >> 7;
            const int32_t fractS = s & 0x7F, fractT = t & 0x7F;
            const int32_t x0 = WrapCoordHw(imageS, w, wrapS), x1 = WrapCoordHw(imageS + 1, w, wrapS);
            const int32_t y0 = WrapCoordHw(imageT, h, wrapT), y1 = WrapCoordHw(imageT + 1, h, wrapT);
            const uint32_t t00 = rgba[(size_t)y0 * (size_t)w + (size_t)x0];
            const uint32_t t10 = rgba[(size_t)y0 * (size_t)w + (size_t)x1];
            const uint32_t t01 = rgba[(size_t)y1 * (size_t)w + (size_t)x0];
            const uint32_t t11 = rgba[(size_t)y1 * (size_t)w + (size_t)x1];
            const uint32_t w00 = (uint32_t)(128 - fractS) * (uint32_t)(128 - fractT);
            const uint32_t w10 = (uint32_t)fractS * (uint32_t)(128 - fractT);
            const uint32_t w01 = (uint32_t)(128 - fractS) * (uint32_t)fractT;
            const uint32_t w11 = (uint32_t)fractS * (uint32_t)fractT;
            uint32_t out = 0;
            for (int ch = 0; ch < 4; ++ch) {
                const uint32_t sh = (uint32_t)(ch * 8);
                const uint32_t sum = ((t00 >> sh) & 0xFFu) * w00 + ((t10 >> sh) & 0xFFu) * w10 +
                                     ((t01 >> sh) & 0xFFu) * w01 + ((t11 >> sh) & 0xFFu) * w11;
                out |= (sum >> 14) << sh;
            }
            return out;
        }
        const int32_t x = WrapCoordHw(s >> 7, w, wrapS);
        const int32_t y = WrapCoordHw(t >> 7, h, wrapT);
        return rgba[(size_t)y * (size_t)w + (size_t)x];
    }

    // Mip selection + optional trilinear blend from S17.7 texel coordinates and s28.4 LOD,
    // following Dolphin software TextureSampler::Sample.
    static WII_FORCEINLINE uint32_t SampleMipFp(const CachedTexture& tex, const GXTextureState& tx,
                                                int32_t s, int32_t t, int32_t lod, bool linear) {
        int32_t baseMip = 0;
        bool mipLinear = false;
        const int32_t lodFract = lod & 0xF;
        if (lod > 0 && tx.mipmapFilter != 0) {
            baseMip = lod >> 4;
            mipLinear = (lodFract != 0 && tx.mipmapFilter == 2);
            if (tx.mipmapFilter == 1 && lodFract >= 8) ++baseMip;
        }
        if (mipLinear) {
            const uint32_t fract = (uint32_t)lodFract;
            const uint32_t c0 = SampleMipLevelFp(tex, baseMip, s, t, linear, tx.wrapS, tx.wrapT);
            const uint32_t c1 = SampleMipLevelFp(tex, baseMip + 1, s, t, linear, tx.wrapS, tx.wrapT);
            uint32_t out = 0;
            for (int ch = 0; ch < 4; ++ch) {
                const uint32_t sh = (uint32_t)(ch * 8);
                const uint32_t v = (((c0 >> sh) & 0xFFu) * (16u - fract) +
                                    ((c1 >> sh) & 0xFFu) * fract) >> 4;
                out |= v << sh;
            }
            return out;
        }
        return SampleMipLevelFp(tex, baseMip, s, t, linear, tx.wrapS, tx.wrapT);
    }

    // Derivative-aware texture sample used by the mip/LOD rasterizer path.
    // With filtering disabled it preserves legacy point sampling of level 0.
    static WII_FORCEINLINE uint32_t SampleTextureDeriv(const CachedTexture& tex, const GXTextureState& tx,
                                                       bool filteringEnabled, float u, float v,
                                                       float duDx, float duDy, float dvDx, float dvDy) {
        if (!filteringEnabled) {
            return SampleCachedTextureFast(tex, tx.wrapS, tx.wrapT, u, v);
        }
        if (tx.mipmapFilter != 0) {
            int32_t lod = 0;
            bool linear = false;
            CalculateLod(tx, tex.width, tex.height, duDx, duDy, dvDx, dvDy, lod, linear);
            const int32_t s = NormToS17_7(u, tex.width);
            const int32_t t = NormToS17_7(v, tex.height);
            return SampleMipFp(tex, tx, s, t, lod, linear);
        }
        if (tx.magFilter != 0 || tx.minFilter != 0) {
            const int64_t fpU = NormTo16_16(u, tex.width);
            const int64_t fpV = NormTo16_16(v, tex.height);
            return SampleBilinearFp(tex.rgba.data(), (int32_t)tex.width, (int32_t)tex.height,
                                    tx.wrapS, tx.wrapT, fpU, fpV);
        }
        return SampleCachedTextureFast(tex, tx.wrapS, tx.wrapT, u, v);
    }

    // Flipper dithering on the RGBA6 EFB write: 2x2 Bayer bias
    //   v' = (v - (v >> 6)) + ((x ^ y) << 1) + y
    // followed by the 6-bit quantisation the hardware applies, expanded back to 8 bits.
    static WII_FORCEINLINE uint32_t ApplyEfbDither(uint32_t rgba, int32_t x, int32_t y) {
        const uint32_t bias = (uint32_t)((((x & 1) ^ (y & 1)) << 1) + (y & 1));
        uint32_t out = rgba & 0xFF000000u;
        for (int sh = 0; sh < 24; sh += 8) {
            uint32_t v = ((rgba >> sh) & 0xFFu);
            v = (v - (v >> 6)) + bias;
            v = std::min(v, 255u) >> 2;
            out |= ((v << 2) | (v >> 4)) << sh;
        }
        return out;
    }

    static WII_FORCEINLINE uint32_t QuantizeEfbColor(uint32_t rgba, uint8_t format, bool dither, int32_t x, int32_t y) {
        if (format == 0) return rgba | 0xFF000000u; // RGB8 has no stored alpha.
        if (format != 1 && format != 2) return rgba;
        uint32_t out = (format == 1) ? 0u : 0xFF000000u;
        const uint32_t rgb = (format == 1 && dither) ? ApplyEfbDither(rgba, x, y) : rgba;
        for (int sh = 0; sh < 24; sh += 8) {
            const uint32_t v = (rgb >> sh) & 255u;
            const uint32_t q = (format == 2 && sh != 8) ? ((v & 0xF8u) | (v >> 5)) : ((v & 0xFCu) | (v >> 6));
            out |= q << sh;
        }
        if (format == 1) out |= (((rgba >> 24) & 0xFCu) | (rgba >> 30)) << 24;
        return out;
    }

private:
    static inline uint32_t SampleCachedTextureFast(const CachedTexture& tex, const GXTextureState& ts, float u, float v) {
        return SampleCachedTextureFast(tex, ts.wrapS, ts.wrapT, u, v);
    }

    static inline int32_t GetKonstComp(const QueuedState& st, uint8_t ksel, int comp) {
        if (ksel <= 7) {
            static const int32_t kFracs[8] = {255, 223, 191, 159, 128, 96, 64, 32};
            return kFracs[ksel];
        }
        if (ksel >= 12 && ksel <= 15) return st.tevKonst[ksel - 12][comp];
        if (ksel >= 16 && ksel <= 19) return st.tevKonst[ksel - 16][0];
        if (ksel >= 20 && ksel <= 23) return st.tevKonst[ksel - 20][1];
        if (ksel >= 24 && ksel <= 27) return st.tevKonst[ksel - 24][2];
        if (ksel >= 28 && ksel <= 31) return st.tevKonst[ksel - 28][3];
        return 255;
    }

    static inline void LoadColor3(uint8_t sel, const int32_t regs[4][4], const int32_t texc[4],
                                  const int32_t rasS[4], const int32_t konstS[4], int32_t out3[3]) {
        switch (sel) {
            case 0:  out3[0] = regs[0][0]; out3[1] = regs[0][1]; out3[2] = regs[0][2]; return;
            case 1:  out3[0] = out3[1] = out3[2] = regs[0][3]; return;
            case 2:  out3[0] = regs[1][0]; out3[1] = regs[1][1]; out3[2] = regs[1][2]; return;
            case 3:  out3[0] = out3[1] = out3[2] = regs[1][3]; return;
            case 4:  out3[0] = regs[2][0]; out3[1] = regs[2][1]; out3[2] = regs[2][2]; return;
            case 5:  out3[0] = out3[1] = out3[2] = regs[2][3]; return;
            case 6:  out3[0] = regs[3][0]; out3[1] = regs[3][1]; out3[2] = regs[3][2]; return;
            case 7:  out3[0] = out3[1] = out3[2] = regs[3][3]; return;
            case 8:  out3[0] = texc[0]; out3[1] = texc[1]; out3[2] = texc[2]; return;
            case 9:  out3[0] = out3[1] = out3[2] = texc[3]; return;
            case 10: out3[0] = rasS[0]; out3[1] = rasS[1]; out3[2] = rasS[2]; return;
            case 11: out3[0] = out3[1] = out3[2] = rasS[3]; return;
            case 12: out3[0] = out3[1] = out3[2] = 255; return;
            case 13: out3[0] = out3[1] = out3[2] = 128; return;
            case 14: out3[0] = konstS[0]; out3[1] = konstS[1]; out3[2] = konstS[2]; return;
            default: out3[0] = out3[1] = out3[2] = 0; return;
        }
    }

    static inline int32_t LoadAlpha1(uint8_t sel, const int32_t regs[4][4], const int32_t texc[4],
                                     const int32_t rasS[4], int32_t konstA) {
        switch (sel) {
            case 0: return regs[0][3];
            case 1: return regs[1][3];
            case 2: return regs[2][3];
            case 3: return regs[3][3];
            case 4: return texc[3];
            case 5: return rasS[3];
            case 6: return konstA;
            default: return 0;
        }
    }

    static inline int32_t ApplyTevStageOp(int32_t a, int32_t b, int32_t c, int32_t d,
                                          uint8_t bias, uint8_t op, uint8_t scale, uint8_t clamp) {
        int32_t sum = (255 - c) * a + c * b;
        int32_t lerp = ((uint32_t)sum <= 65025u) ? (((sum + 128) * 257) >> 16) : ((sum + 127) / 255);
        int32_t res = (op == 0) ? (d + lerp) : (d - lerp);
        if (bias == 1) res += 128;
        else if (bias == 2) res -= 128;
        if (scale == 1) res *= 2;
        else if (scale == 2) res *= 4;
        else if (scale == 3) res /= 2;
        if (clamp) res = std::clamp(res, 0, 255);
        return res;
    }

    static inline uint32_t EvalTevCompareRGB(uint8_t scale, uint8_t op, const int32_t ca[3], const int32_t cb[3]) {
        // TEV compare mode (bias == 3): scale=0:R8, 1:GR16, 2:BGR24, 3:RGB8; op=0:GT, 1:EQ
        if (scale == 3) {
            uint32_t mask = 0;
            for (int comp = 0; comp < 3; ++comp) {
                uint32_t a = (uint32_t)(ca[comp] & 0xFF);
                uint32_t b = (uint32_t)(cb[comp] & 0xFF);
                if ((op == 0) ? (a > b) : (a == b)) mask |= (1u << comp);
            }
            return mask;
        }
        uint32_t a = (uint32_t)(ca[0] & 0xFF);
        uint32_t b = (uint32_t)(cb[0] & 0xFF);
        if (scale >= 1) {
            a |= (uint32_t)(ca[1] & 0xFF) << 8;
            b |= (uint32_t)(cb[1] & 0xFF) << 8;
        }
        if (scale >= 2) {
            a |= (uint32_t)(ca[2] & 0xFF) << 16;
            b |= (uint32_t)(cb[2] & 0xFF) << 16;
        }
        return ((op == 0) ? (a > b) : (a == b)) ? 7u : 0u;
    }

    static inline int32_t Mul255(int32_t a, int32_t b) { return ((a * b + 128) * 257) >> 16; }
    static inline int32_t Lerp255(int32_t a, int32_t b, int32_t c) { return (((255 - c) * a + c * b + 128) * 257) >> 16; }
    static inline bool IsByte1(int32_t v) { return (uint32_t)v <= 255u; }
    static inline bool IsByte3(const int32_t v[4]) { return (uint32_t)(v[0] | v[1] | v[2]) <= 255u; }
    static inline bool IsStdStage(const TEVStage& ts) {
        return ts.colorBias == 0 && ts.colorOp == 0 && ts.colorScale == 0 && ts.colorClamp == 1 &&
               ts.alphaBias == 0 && ts.alphaOp == 0 && ts.alphaScale == 0 && ts.alphaClamp == 1 &&
               ts.colorRegId == 0 && ts.alphaRegId == 0;
    }
    static inline uint32_t PackRGBA(const uint8_t s[4]) {
        return (uint32_t)s[0] | ((uint32_t)s[1] << 8) | ((uint32_t)s[2] << 16) | ((uint32_t)s[3] << 24);
    }
    static inline uint32_t Div255_1(uint32_t x) { return (x + (x >> 8) + 1u) >> 8; }
    static inline uint32_t Div255_RB(uint32_t xRB) {
        return ((xRB + ((xRB >> 8) & 0x00FF00FFu) + 0x00010001u) >> 8) & 0x00FF00FFu;
    }

    static WII_FORCEINLINE uint8_t EvalFastAlpha(const QueuedState& st, int32_t ta, int32_t t1a, int32_t ra) {
        const int32_t c0 = st.tevFastC0[3], c1 = st.tevFastC1[3], c2 = st.tevFastC2[3];
        switch (st.tevFastAlphaMode) {
            case ALPHA_TEX_MUL_RAS:     return (uint8_t)Mul255(ta, ra);
            case ALPHA_TEX:             return (uint8_t)ta;
            case ALPHA_RAS:             return (uint8_t)ra;
            case ALPHA_CONST:           return (uint8_t)c0;
            case ALPHA_TEX_MUL_CONST:   return (uint8_t)Mul255(ta, c0);
            case ALPHA_RAS_MUL_CONST:   return (uint8_t)Mul255(ra, c0);
            case ALPHA_TEX_RAS_CONST:   return (uint8_t)Mul255(Mul255(ta, ra), c0);
            case ALPHA_TEX_CONST_RAS:   return (uint8_t)Mul255(Mul255(ta, c0), ra);
            case ALPHA_TEX_CONST2:      return (uint8_t)Mul255(Mul255(ta, c0), c1);
            case ALPHA_RAS_CONST2:      return (uint8_t)Mul255(Mul255(ra, c0), c1);
            case ALPHA_LERP_TEXA:       return (uint8_t)Lerp255(c0, c1, ta);
            case ALPHA_LERP_TEXA_CONST: return (uint8_t)Mul255(Lerp255(c0, c1, ta), c2);
            case ALPHA_LERP_TEXA_RAS:   return (uint8_t)Mul255(Lerp255(c0, c1, ta), ra);
            case ALPHA_DUAL_TEX_MUL: {
                const int32_t a0 = (st.tevFastSub == ALPHA_TEX) ? ta : (st.tevFastSub == ALPHA_RAS) ? ra :
                                   (st.tevFastSub == ALPHA_CONST) ? c0 :
                                   (st.tevFastSub == ALPHA_TEX_MUL_RAS) ? Mul255(ta, ra) :
                                   (st.tevFastSub == ALPHA_TEX_MUL_CONST) ? Mul255(ta, c0) : Mul255(ra, c0);
                return (uint8_t)Mul255(a0, t1a);
            }
            default: return (uint8_t)ta;
        }
    }

    template <typename SampleFn>
    static inline void EvalTevStage(const QueuedState& state, const int32_t regs[4][4], const int32_t ras[4],
                                    SampleFn&& sampleTex, uint8_t s, int32_t nr[4]) {
        const auto& st = state.tevStages[s];
        const auto& info = state.stageInfo[s];
        int32_t texc[4] = {255, 255, 255, 255};
        if (info.readsTex) {
            const uint32_t c = sampleTex(s);
            const int32_t rawT[4] = {
                (int32_t)(c & 0xFFu), (int32_t)((c >> 8) & 0xFFu),
                (int32_t)((c >> 16) & 0xFFu), (int32_t)((c >> 24) & 0xFFu)
            };
            if (state.identitySwaps) std::memcpy(texc, rawT, sizeof(texc));
            else { const uint8_t* tsw = state.swapTable[st.tswap & 3]; for (int k = 0; k < 4; ++k) texc[k] = rawT[tsw[k]]; }
        }
        int32_t rasSwapped[4];
        const int32_t* rasS = regs[0];
        if (info.readsRas) {
            if (state.identitySwaps) rasS = ras;
            else { const uint8_t* rsw = state.swapTable[st.rswap & 3]; for (int k = 0; k < 4; ++k) rasSwapped[k] = ras[rsw[k]]; rasS = rasSwapped; }
        }
        const int32_t* konstS = state.konstResolved[s];

        int32_t ca[3], cb[3], cc[3], cd[3];
        if (info.cOpTag == TEVOP_ZERO) { nr[0] = nr[1] = nr[2] = 0; }
        else if (info.cOpTag == TEVOP_COPY_D) { LoadColor3(st.colorInD, regs, texc, rasS, konstS, nr); }
        else if (info.cOpTag == TEVOP_MUL_BC) {
            LoadColor3(st.colorInB, regs, texc, rasS, konstS, cb); LoadColor3(st.colorInC, regs, texc, rasS, konstS, cc);
            for (int k = 0; k < 3; ++k) nr[k] = Mul255(cb[k], cc[k]);
        } else if (info.cOpTag == TEVOP_LERP) {
            LoadColor3(st.colorInA, regs, texc, rasS, konstS, ca); LoadColor3(st.colorInB, regs, texc, rasS, konstS, cb);
            LoadColor3(st.colorInC, regs, texc, rasS, konstS, cc);
            for (int k = 0; k < 3; ++k) nr[k] = Lerp255(ca[k], cb[k], cc[k]);
        } else {
            LoadColor3(st.colorInA, regs, texc, rasS, konstS, ca); LoadColor3(st.colorInB, regs, texc, rasS, konstS, cb);
            LoadColor3(st.colorInC, regs, texc, rasS, konstS, cc); LoadColor3(st.colorInD, regs, texc, rasS, konstS, cd);
            if (info.cOpTag == TEVOP_FULL_CLAMP) {
                for (int k = 0; k < 3; ++k) nr[k] = ApplyTevStageOp(ca[k], cb[k], cc[k], cd[k], 0, 0, 0, 1);
            } else if (st.colorBias == 3) {
                const uint32_t cmask = EvalTevCompareRGB(st.colorScale, st.colorOp, ca, cb);
                for (int k = 0; k < 3; ++k) { int32_t res = cd[k] + ((cmask & (1u << k)) ? cc[k] : 0); nr[k] = st.colorClamp ? std::clamp(res, 0, 255) : res; }
            } else {
                for (int k = 0; k < 3; ++k) nr[k] = ApplyTevStageOp(ca[k], cb[k], cc[k], cd[k], st.colorBias, st.colorOp, st.colorScale, st.colorClamp);
            }
        }

        if (info.aOpTag == TEVOP_ZERO) { nr[3] = 0; }
        else if (info.aOpTag == TEVOP_COPY_D) { nr[3] = LoadAlpha1(st.alphaInD, regs, texc, rasS, konstS[3]); }
        else if (info.aOpTag == TEVOP_MUL_BC) {
            nr[3] = Mul255(LoadAlpha1(st.alphaInB, regs, texc, rasS, konstS[3]), LoadAlpha1(st.alphaInC, regs, texc, rasS, konstS[3]));
        } else if (info.aOpTag == TEVOP_LERP) {
            nr[3] = Lerp255(LoadAlpha1(st.alphaInA, regs, texc, rasS, konstS[3]),
                            LoadAlpha1(st.alphaInB, regs, texc, rasS, konstS[3]),
                            LoadAlpha1(st.alphaInC, regs, texc, rasS, konstS[3]));
        } else {
            const int32_t aa = LoadAlpha1(st.alphaInA, regs, texc, rasS, konstS[3]);
            const int32_t ab = LoadAlpha1(st.alphaInB, regs, texc, rasS, konstS[3]);
            const int32_t ac = LoadAlpha1(st.alphaInC, regs, texc, rasS, konstS[3]);
            const int32_t ad = LoadAlpha1(st.alphaInD, regs, texc, rasS, konstS[3]);
            if (info.aOpTag == TEVOP_FULL_CLAMP) {
                nr[3] = ApplyTevStageOp(aa, ab, ac, ad, 0, 0, 0, 1);
            } else if (st.alphaBias == 3) {
                uint32_t amask = 0;
                if (st.alphaScale == 3) {
                    uint32_t a = (uint32_t)(aa & 0xFF), b = (uint32_t)(ab & 0xFF);
                    amask = ((st.alphaOp == 0) ? (a > b) : (a == b)) ? 1u : 0u;
                } else {
                    if (info.cOpTag < TEVOP_LERP) { LoadColor3(st.colorInA, regs, texc, rasS, konstS, ca); LoadColor3(st.colorInB, regs, texc, rasS, konstS, cb); }
                    amask = EvalTevCompareRGB(st.alphaScale, st.alphaOp, ca, cb);
                }
                int32_t res = ad + ((amask & 1u) ? ac : 0);
                nr[3] = st.alphaClamp ? std::clamp(res, 0, 255) : res;
            } else {
                nr[3] = ApplyTevStageOp(aa, ab, ac, ad, st.alphaBias, st.alphaOp, st.alphaScale, st.alphaClamp);
            }
        }
    }

    template <typename SampleFn>
    static WII_NOINLINE void EvaluateTEVGeneric(const QueuedState& state, const int32_t ras[4], const int32_t ras1[4], SampleFn&& sampleTex, uint8_t out[4]) {
        const uint8_t nStages = std::min<uint8_t>(state.activeTevStages, 16);
        int32_t regs[4][4];
        if (state.usesRegs123) std::memcpy(regs, state.tevReg, sizeof(regs));
        else std::memcpy(regs[0], state.tevReg[0], sizeof(regs[0]));
        for (uint8_t s = 0; s < nStages; ++s) {
            int32_t nr[4];
            EvalTevStage(state, regs, (state.tevStages[s].rasChan == 1) ? ras1 : ras, sampleTex, s, nr);
            const uint8_t cD = state.usesRegs123 ? (state.tevStages[s].colorRegId & 3) : 0;
            const uint8_t aD = state.usesRegs123 ? (state.tevStages[s].alphaRegId & 3) : 0;
            regs[cD][0] = nr[0]; regs[cD][1] = nr[1]; regs[cD][2] = nr[2]; regs[aD][3] = nr[3];
        }
        for (int k = 0; k < 4; ++k) out[k] = (uint8_t)std::clamp(regs[0][k], 0, 255);
    }

    template <typename SampleFn>
    static WII_FORCEINLINE void EvaluateTEVImpl(const QueuedState& state, const int32_t ras[4], const int32_t ras1[4], SampleFn&& sampleTex, uint8_t out[4]) {
        switch (state.tevFastMode) {
            case TEV_CONST:
                std::memcpy(out, state.tevFastC0, 4); return;
            case TEV_PASS_RAS:
                for (int k = 0; k < 4; ++k) out[k] = (uint8_t)std::clamp(ras[k], 0, 255);
                return;
            case TEV_REPLACE_TEX: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                out[0] = (uint8_t)c; out[1] = (uint8_t)(c >> 8); out[2] = (uint8_t)(c >> 16); out[3] = (uint8_t)(c >> 24);
                return;
            }
            case TEV_TEX_ONLY_COLOR: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                out[0] = (uint8_t)c; out[1] = (uint8_t)(c >> 8); out[2] = (uint8_t)(c >> 16);
                out[3] = EvalFastAlpha(state, (int32_t)((c >> 24) & 0xFFu), 0, ras[3]);
                return;
            }
            case TEV_TEX_MUL_RAS: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                out[0] = (uint8_t)Mul255((int32_t)(c & 0xFFu), ras[0]);
                out[1] = (uint8_t)Mul255((int32_t)((c >> 8) & 0xFFu), ras[1]);
                out[2] = (uint8_t)Mul255((int32_t)((c >> 16) & 0xFFu), ras[2]);
                out[3] = EvalFastAlpha(state, (int32_t)((c >> 24) & 0xFFu), 0, ras[3]);
                return;
            }
            case TEV_TEX_MUL_CONST: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                int32_t r = Mul255((int32_t)(c & 0xFFu), state.tevFastC0[0]);
                int32_t g = Mul255((int32_t)((c >> 8) & 0xFFu), state.tevFastC0[1]);
                int32_t b = Mul255((int32_t)((c >> 16) & 0xFFu), state.tevFastC0[2]);
                if (state.tevFastFlags) { r = Mul255(r, state.tevFastC1[0]); g = Mul255(g, state.tevFastC1[1]); b = Mul255(b, state.tevFastC1[2]); }
                out[0] = (uint8_t)r; out[1] = (uint8_t)g; out[2] = (uint8_t)b;
                out[3] = EvalFastAlpha(state, (int32_t)((c >> 24) & 0xFFu), 0, ras[3]);
                return;
            }
            case TEV_TEX_MUL_ADD_CONST: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                int32_t r = Mul255((int32_t)(c & 0xFFu), state.tevFastC0[0]);
                int32_t g = Mul255((int32_t)((c >> 8) & 0xFFu), state.tevFastC0[1]);
                int32_t b = Mul255((int32_t)((c >> 16) & 0xFFu), state.tevFastC0[2]);
                if (state.tevFastFlags) { r = Mul255(r, state.tevFastC1[0]); g = Mul255(g, state.tevFastC1[1]); b = Mul255(b, state.tevFastC1[2]); }
                out[0] = (uint8_t)std::min(r + state.tevFastC2[0], 255);
                out[1] = (uint8_t)std::min(g + state.tevFastC2[1], 255);
                out[2] = (uint8_t)std::min(b + state.tevFastC2[2], 255);
                out[3] = EvalFastAlpha(state, (int32_t)((c >> 24) & 0xFFu), 0, ras[3]);
                return;
            }
            case TEV_TEX_MUL_RAS_CONST: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                for (int k = 0; k < 3; ++k) {
                    const int32_t tc = (int32_t)((c >> (k * 8)) & 0xFFu);
                    const int32_t a = state.tevFastFlags ? state.tevFastC0[k] : ras[k];
                    const int32_t b = state.tevFastFlags ? ras[k] : state.tevFastC0[k];
                    out[k] = (uint8_t)Mul255(Mul255(tc, a), b);
                }
                out[3] = EvalFastAlpha(state, (int32_t)((c >> 24) & 0xFFu), 0, ras[3]);
                return;
            }
            case TEV_TEX_LERP_CONST: {
                const uint32_t c = sampleTex(state.tevFastTexS0);
                const int32_t ta = (int32_t)((c >> 24) & 0xFFu);
                const bool useA = (state.tevFastFlags & 1) != 0;
                int32_t r = Lerp255(state.tevFastC0[0], state.tevFastC1[0], useA ? ta : (int32_t)(c & 0xFFu));
                int32_t g = Lerp255(state.tevFastC0[1], state.tevFastC1[1], useA ? ta : (int32_t)((c >> 8) & 0xFFu));
                int32_t b = Lerp255(state.tevFastC0[2], state.tevFastC1[2], useA ? ta : (int32_t)((c >> 16) & 0xFFu));
                const uint8_t post = state.tevFastFlags >> 1;
                if (post == 1) { r = Mul255(r, ras[0]); g = Mul255(g, ras[1]); b = Mul255(b, ras[2]); }
                else if (post == 2) { r = Mul255(r, state.tevFastC2[0]); g = Mul255(g, state.tevFastC2[1]); b = Mul255(b, state.tevFastC2[2]); }
                out[0] = (uint8_t)r; out[1] = (uint8_t)g; out[2] = (uint8_t)b;
                out[3] = EvalFastAlpha(state, ta, 0, ras[3]);
                return;
            }
            case TEV_DUAL_TEX_MOD: {
                const uint32_t c0px = sampleTex(state.tevFastTexS0), c1px = sampleTex(state.tevFastTexS1);
                int32_t r = (int32_t)(c0px & 0xFFu), g = (int32_t)((c0px >> 8) & 0xFFu), b = (int32_t)((c0px >> 16) & 0xFFu);
                const int32_t t0a = (int32_t)((c0px >> 24) & 0xFFu), t1a = (int32_t)((c1px >> 24) & 0xFFu);
                const uint8_t s0Mode = state.tevFastFlags & 3;
                if (s0Mode == 1) { r = Mul255(r, ras[0]); g = Mul255(g, ras[1]); b = Mul255(b, ras[2]); }
                else if (s0Mode == 2) { r = Mul255(r, state.tevFastC0[0]); g = Mul255(g, state.tevFastC0[1]); b = Mul255(b, state.tevFastC0[2]); }
                const bool s1TexA = (state.tevFastFlags & 16) != 0;
                const int32_t f0 = s1TexA ? t1a : (int32_t)(c1px & 0xFFu);
                const int32_t f1 = s1TexA ? t1a : (int32_t)((c1px >> 8) & 0xFFu);
                const int32_t f2 = s1TexA ? t1a : (int32_t)((c1px >> 16) & 0xFFu);
                const uint8_t s1Op = (state.tevFastFlags >> 2) & 3;
                if (s1Op == 0) { r = Mul255(r, f0); g = Mul255(g, f1); b = Mul255(b, f2); }
                else if (s1Op == 1) { r = Lerp255(r, state.tevFastC1[0], f0); g = Lerp255(g, state.tevFastC1[1], f1); b = Lerp255(b, state.tevFastC1[2], f2); }
                else if (s1Op == 2) { r = Lerp255(state.tevFastC1[0], r, f0); g = Lerp255(state.tevFastC1[1], g, f1); b = Lerp255(state.tevFastC1[2], b, f2); }
                else { r = std::min(r + f0, 255); g = std::min(g + f1, 255); b = std::min(b + f2, 255); }
                out[0] = (uint8_t)r; out[1] = (uint8_t)g; out[2] = (uint8_t)b;
                out[3] = (state.tevFastFlags & 32) ? EvalFastAlpha(state, t1a, t1a, ras[3]) : EvalFastAlpha(state, t0a, t1a, ras[3]);
                return;
            }
            case TEV_LERP2_MUL_ADD: {
                const uint32_t c0px = sampleTex(0);
                const uint32_t c1px = (state.singleTexPtr != nullptr) ? c0px : sampleTex(1);
                const int32_t t0a = (int32_t)((c0px >> 24) & 0xFFu), t1a = (int32_t)((c1px >> 24) & 0xFFu);
                int32_t r = Lerp255(Lerp255((int32_t)(c0px & 0xFFu), t0a, state.tevFastC0[0]), (int32_t)(c1px & 0xFFu), state.tevFastC1[0]);
                int32_t g = Lerp255(Lerp255((int32_t)((c0px >> 8) & 0xFFu), t0a, state.tevFastC0[1]), (int32_t)((c1px >> 8) & 0xFFu), state.tevFastC1[1]);
                int32_t b = Lerp255(Lerp255((int32_t)((c0px >> 16) & 0xFFu), t0a, state.tevFastC0[2]), (int32_t)((c1px >> 16) & 0xFFu), state.tevFastC1[2]);
                r = Mul255(Mul255(r, state.tevFastC2[0]), state.tevFastC3[0]) + state.tevFastC4[0];
                g = Mul255(Mul255(g, state.tevFastC2[1]), state.tevFastC3[1]) + state.tevFastC4[1];
                b = Mul255(Mul255(b, state.tevFastC2[2]), state.tevFastC3[2]) + state.tevFastC4[2];
                out[0] = (uint8_t)std::min(r, 255); out[1] = (uint8_t)std::min(g, 255); out[2] = (uint8_t)std::min(b, 255);
                out[3] = (uint8_t)Mul255(Mul255(t1a, state.tevFastC0[3]), state.tevFastC1[3]);
                return;
            }
            default:
                EvaluateTEVGeneric(state, ras, ras1, std::forward<SampleFn>(sampleTex), out);
                return;
        }
    }

    static WII_NOINLINE void EvaluateTEVIndirect(const QueuedState& state, const int32_t ras[4], const int32_t ras1[4],
                                                 const float u[8], const float v[8], uint8_t out[4],
                                                 const float* duDx = nullptr, const float* dvDx = nullptr,
                                                 const float* duDy = nullptr, const float* dvDy = nullptr) {
        const bool deriv = (duDx && dvDx && duDy && dvDy);
        const uint8_t nInd = std::min<uint8_t>(state.numIndStages, 4);
        uint8_t indRaw[4][3]{}; // [b][0=A(S), 1=B(T), 2=G(U)]
        for (uint8_t b = 0; b < nInd; ++b) {
            if (!state.indTex[b]) continue;
            const auto& cfg = state.indStages[b];
            const uint8_t tc = cfg.texCoord & 7;
            const float invSS = kPow2Neg[cfg.scaleS & 0xFu];
            const float invST = kPow2Neg[cfg.scaleT & 0xFu];
            const auto& txsInd = state.textures[cfg.texMap & 7];
            const float uInd = u[tc] * invSS, vInd = v[tc] * invST;
            const uint32_t c = deriv
                ? SampleTextureDeriv(*state.indTex[b], txsInd, state.textureFilterEnabled, uInd, vInd,
                                     duDx[tc] * invSS, duDy[tc] * invSS, dvDx[tc] * invST, dvDy[tc] * invST)
                : SampleCachedTextureFast(*state.indTex[b], txsInd, uInd, vInd);
            indRaw[b][0] = (uint8_t)((c >> 24) & 0xFFu);
            indRaw[b][1] = (uint8_t)((c >> 16) & 0xFFu);
            indRaw[b][2] = (uint8_t)((c >> 8) & 0xFFu);
        }

        const uint8_t nStages = std::min<uint8_t>(state.activeTevStages, 16);
        int32_t regs[4][4];
        if (state.usesRegs123) std::memcpy(regs, state.tevReg, sizeof(regs));
        else std::memcpy(regs[0], state.tevReg[0], sizeof(regs[0]));

        int32_t prevTcS = 0, prevTcT = 0;
        int32_t alphaBump = 0;
        for (uint8_t s = 0; s < nStages; ++s) {
            const auto& ts = state.tevStages[s];
            const uint8_t tc = ts.texCoord & 7;
            const uint32_t texW = state.stageTex[s] ? state.stageTex[s]->width : std::max<uint32_t>(1, state.textures[ts.texMap & 7].width);
            const uint32_t texH = state.stageTex[s] ? state.stageTex[s]->height : std::max<uint32_t>(1, state.textures[ts.texMap & 7].height);
            const int32_t baseS = (int32_t)std::clamp<int64_t>(FastFloor64((double)u[tc] * (double)texW * 128.0), INT32_MIN / 4, INT32_MAX / 4);
            const int32_t baseT = (int32_t)std::clamp<int64_t>(FastFloor64((double)v[tc] * (double)texH * 128.0), INT32_MIN / 4, INT32_MAX / 4);

            int32_t dS = 0, dT = 0;
            if (ts.indStage < nInd) {
                const uint8_t* raw = indRaw[ts.indStage];
                if (ts.indAlphaSel != 0) {
                    const uint8_t rc = raw[ts.indAlphaSel - 1];
                    switch (ts.indFmt) {
                        case 0: alphaBump = rc & 0xF8; break;
                        case 1: alphaBump = (rc << 5) & 0xE0; break;
                        case 2: alphaBump = (rc << 4) & 0xF0; break;
                        default: alphaBump = (rc << 3) & 0xF8; break;
                    }
                }
                if (ts.indMtxSel != 0) {
                    int32_t indVec[3];
                    if (ts.indFmt == 0) {
                        indVec[0] = (int32_t)raw[0] + ((ts.indBias & 1) ? -128 : 0);
                        indVec[1] = (int32_t)raw[1] + ((ts.indBias & 2) ? -128 : 0);
                        indVec[2] = (int32_t)raw[2] + ((ts.indBias & 4) ? -128 : 0);
                    } else {
                        const uint8_t rsh = (uint8_t)(2 + ts.indFmt);
                        indVec[0] = (int32_t)(raw[0] >> rsh) + ((ts.indBias & 1) ? 1 : 0);
                        indVec[1] = (int32_t)(raw[1] >> rsh) + ((ts.indBias & 2) ? 1 : 0);
                        indVec[2] = (int32_t)(raw[2] >> rsh) + ((ts.indBias & 4) ? 1 : 0);
                    }
                    if (ts.indMtxSel >= 1 && ts.indMtxSel <= 3) {
                        const auto& mtx = state.indMtx[ts.indMtxSel - 1];
                        const int64_t rS = (int64_t)mtx.m[0][0] * indVec[0] + (int64_t)mtx.m[0][1] * indVec[1] + (int64_t)mtx.m[0][2] * indVec[2];
                        const int64_t rT = (int64_t)mtx.m[1][0] * indVec[0] + (int64_t)mtx.m[1][1] * indVec[1] + (int64_t)mtx.m[1][2] * indVec[2];
                        dS = ShiftScaleS17_7(rS, mtx.scaleExp - 3);
                        dT = ShiftScaleS17_7(rT, mtx.scaleExp - 3);
                    } else if (ts.indMtxSel >= 5 && ts.indMtxSel <= 7) {
                        const int32_t sh = state.indMtx[ts.indMtxSel - 5].scaleExp - 8;
                        dS = ShiftScaleS17_7((int64_t)baseS * indVec[0], sh);
                        dT = ShiftScaleS17_7((int64_t)baseT * indVec[0], sh);
                    } else if (ts.indMtxSel >= 9 && ts.indMtxSel <= 11) {
                        const int32_t sh = state.indMtx[ts.indMtxSel - 9].scaleExp - 8;
                        dS = ShiftScaleS17_7((int64_t)baseS * indVec[1], sh);
                        dT = ShiftScaleS17_7((int64_t)baseT * indVec[1], sh);
                    }
                }
            }

            int32_t curS = IndWrapCoord(baseS, ts.indWrapS) + dS;
            int32_t curT = IndWrapCoord(baseT, ts.indWrapT) + dT;
            if (ts.indAddPrev) { curS += prevTcS; curT += prevTcT; }
            prevTcS = curS;
            prevTcT = curT;

            int32_t stageRasArr[4];
            const int32_t* stageRas = (ts.rasChan == 1) ? ras1 : ras;
            if (ts.rasChan == 5 || ts.rasChan == 6) {
                const int32_t ab = (ts.rasChan == 6) ? (alphaBump | (alphaBump >> 5)) : alphaBump;
                stageRasArr[0] = stageRasArr[1] = stageRasArr[2] = stageRasArr[3] = ab;
                stageRas = stageRasArr;
            }

            int32_t nr[4];
            EvalTevStage(state, regs, stageRas, [&](uint8_t si) -> uint32_t {
                const CachedTexture* tex = state.stageTex[si];
                if (!tex) return 0xFFFFFFFFu;
                const auto& txs = state.textures[state.tevStages[si].texMap & 7];
                if (deriv) {
                    const uint8_t stc = state.tevStages[si].texCoord & 7;
                    if (state.textureFilterEnabled && txs.mipmapFilter != 0) {
                        int32_t lod = 0;
                        bool linear = false;
                        CalculateLod(txs, tex->width, tex->height,
                                     duDx[stc], duDy[stc], dvDx[stc], dvDy[stc], lod, linear);
                        return SampleMipFp(*tex, txs, curS, curT, lod, linear);
                    }
                    if (state.textureFilterEnabled && (txs.magFilter != 0 || txs.minFilter != 0)) {
                        return SampleBilinearFp(tex->rgba.data(), (int32_t)tex->width, (int32_t)tex->height,
                                                txs.wrapS, txs.wrapT, (int64_t)curS << 9, (int64_t)curT << 9);
                    }
                }
                const int32_t tx = WrapCoordFast(curS >> 7, (int32_t)tex->width, txs.wrapS);
                const int32_t ty = WrapCoordFast(curT >> 7, (int32_t)tex->height, txs.wrapT);
                return tex->rgba[(size_t)ty * tex->width + (size_t)tx];
            }, s, nr);
            const uint8_t cD = state.usesRegs123 ? (ts.colorRegId & 3) : 0;
            const uint8_t aD = state.usesRegs123 ? (ts.alphaRegId & 3) : 0;
            regs[cD][0] = nr[0]; regs[cD][1] = nr[1]; regs[cD][2] = nr[2]; regs[aD][3] = nr[3];
        }
        for (int k = 0; k < 4; ++k) out[k] = (uint8_t)std::clamp(regs[0][k], 0, 255);
    }

    static void EvaluateTEV(const QueuedState& state, const int32_t ras[4], const int32_t ras1[4], const float u[8], const float v[8],
                            uint8_t out[4]) {
        // Exact legacy path: point-sampled level-0 fast fetch (gx_filter=fast / filtering
        // disabled) and non-mip textures keep their old behavior.
        if (!state.anyMip || !state.textureFilterEnabled) {
            if (!state.hasIndirect) {
                EvaluateTEVImpl(state, ras, ras1, [&](uint8_t s) -> uint32_t {
                    const uint8_t tc = state.tevStages[s].texCoord & 7;
                    return SampleCachedTextureFast(*state.stageTex[s], state.textures[state.tevStages[s].texMap & 7], u[tc], v[tc]);
                }, out);
                return;
            }
            EvaluateTEVIndirect(state, ras, ras1, u, v, out);
            return;
        }
        // Mip/LOD path without screen-space derivatives: zero-gradient fallback (min_lod).
        static const float kZeroDeriv[8] = {};
        EvaluateTEV(state, ras, ras1, u, v, kZeroDeriv, kZeroDeriv, kZeroDeriv, kZeroDeriv, out);
    }

    // Mip/LOD-aware entry point. Derivatives are normalized screen-space derivatives of the
    // stage texture coordinates (duDx[t], dvDx[t], duDy[t], dvDy[t]).
    static void EvaluateTEV(const QueuedState& state, const int32_t ras[4], const int32_t ras1[4],
                            const float u[8], const float v[8],
                            const float duDx[8], const float dvDx[8],
                            const float duDy[8], const float dvDy[8],
                            uint8_t out[4]) {
        if (!state.anyMip || !state.textureFilterEnabled) {
            EvaluateTEV(state, ras, ras1, u, v, out);
            return;
        }
        if (!state.hasIndirect) {
            EvaluateTEVImpl(state, ras, ras1, [&](uint8_t s) -> uint32_t {
                const CachedTexture* tex = state.stageTex[s];
                if (!tex) return 0xFFFFFFFFu;
                const uint8_t tc = state.tevStages[s].texCoord & 7;
                const auto& tx = state.textures[state.tevStages[s].texMap & 7];
                return SampleTextureDeriv(*tex, tx, state.textureFilterEnabled, u[tc], v[tc],
                                          duDx[tc], duDy[tc], dvDx[tc], dvDy[tc]);
            }, out);
            return;
        }
        EvaluateTEVIndirect(state, ras, ras1, u, v, out, duDx, dvDx, duDy, dvDy);
    }

    static inline bool TestAlpha(uint8_t a, uint8_t ref, uint8_t comp) {
        switch (comp) {
            case 0: return false;
            case 1: return a < ref;
            case 2: return a == ref;
            case 3: return a <= ref;
            case 4: return a > ref;
            case 5: return a != ref;
            case 6: return a >= ref;
            default: return true;
        }
    }

    static inline bool AlphaPass(uint8_t a, const QueuedState& st) {
        bool pass0 = TestAlpha(a, st.alphaRef0, st.alphaComp0);
        bool pass1 = TestAlpha(a, st.alphaRef1, st.alphaComp1);
        return (st.alphaLogic == 0) ? (pass0 && pass1) :
               (st.alphaLogic == 1) ? (pass0 || pass1) :
               (st.alphaLogic == 2) ? (pass0 != pass1) : (pass0 == pass1);
    }

    static inline bool ZPass24(uint32_t z24, uint32_t curZ24, uint8_t zFunc) {
        switch (zFunc) {
            case 0: return false;
            case 1: return z24 < curZ24;
            case 2: return z24 == curZ24;
            case 3: return z24 <= curZ24;
            case 4: return z24 > curZ24;
            case 5: return z24 != curZ24;
            case 6: return z24 >= curZ24;
            default: return true;
        }
    }

    static WII_FORCEINLINE void BlendSrcAlphaInvSrcAlpha(uint32_t& dstSlot, const uint8_t src[4], bool alphaUpdate) {
        const uint32_t a = src[3];
        if (a == 0) {
            if (alphaUpdate) dstSlot &= 0x00FFFFFFu;
            return;
        }
        if (a == 255) {
            const uint32_t rgb = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16);
            dstSlot = alphaUpdate ? (rgb | 0xFF000000u) : ((dstSlot & 0xFF000000u) | rgb);
            return;
        }
        const uint32_t dstPx = dstSlot;
        const uint32_t ia = 255u - a;
        const uint32_t srcRB = (uint32_t)src[0] | ((uint32_t)src[2] << 16);
        const uint32_t outRB = Div255_RB(srcRB * a + (dstPx & 0x00FF00FFu) * ia);
        const uint32_t outG  = Div255_1((uint32_t)src[1] * a + ((dstPx >> 8) & 0xFFu) * ia) << 8;
        const uint32_t outA  = alphaUpdate ? (a << 24) : (dstPx & 0xFF000000u);
        dstSlot = outRB | outG | outA;
    }

    static inline bool FogActive(const QueuedState& st) {
        return st.fogFsel == 2 || (st.fogFsel >= 4 && st.fogFsel <= 7);
    }

    static inline void ApplyFog(uint8_t out[4], const uint8_t src[4], const QueuedState& st, uint32_t z24, uint32_t x) {
        out[0] = src[0]; out[1] = src[1]; out[2] = src[2]; out[3] = src[3];
        if (!FogActive(st)) return;
        float ze = 0.0f;
        if (st.fogProj) {
            ze = st.fogA * ((float)(z24 & 0x00FFFFFFu) * (1.0f / 16777216.0f));
        } else {
            const uint32_t zShift = (st.fogBShft < 24u) ? ((z24 & 0x00FFFFFFu) >> st.fogBShft) : 0u;
            const int32_t denom = (int32_t)st.fogBMag - (int32_t)zShift;
            ze = (denom > 0) ? ((st.fogA * 16777216.0f) / (float)denom) : (st.fogA >= 0.0f ? (st.fogC + 1.0f) : st.fogC);
        }
        if (st.fogRangeEnabled && st.fogRangeW > 0.0f) {
            const float offset = (2.0f * ((float)x / st.fogRangeW)) - 1.0f - st.fogRangeCenter;
            const float fidx = std::clamp(9.0f - std::abs(offset) * 9.0f, 0.0f, 9.0f);
            const uint32_t il = (uint32_t)fidx, iu = il + 1u;
            const float kl = st.fogRangeK[il], ku = st.fogRangeK[iu];
            const float k = kl + (ku - kl) * (fidx - (float)il);
            if (k > 0.0f) ze *= std::sqrt(offset * offset + k * k) / k;
        }
        float k = ze - st.fogC;
        if (!(k > 0.0f)) k = 0.0f;
        else if (k > 1.0f) k = 1.0f;
        float w = 0.0f;
        switch (st.fogFsel) {
            case 2: w = k; break;
            case 4: w = 1.0f - std::exp2f(-8.0f * k); break;
            case 5: w = 1.0f - std::exp2f(-8.0f * k * k); break;
            case 6: { float u = 1.0f - k; w = std::exp2f(-8.0f * u); break; }
            case 7: { float u = 1.0f - k; w = std::exp2f(-8.0f * u * u); break; }
            default: return;
        }
        w = std::clamp(w, 0.0f, 1.0f);
        const float invW = 1.0f - w;
        for (int c = 0; c < 3; ++c) {
            int blended = (int)std::lround((float)out[c] * invW + (float)st.fogColor[c] * w);
            out[c] = (uint8_t)std::clamp(blended, 0, 255);
        }
    }

    WII_FORCEINLINE void FinishEfbWrite(size_t idx, const QueuedState& st) {
        if (st.efbPixelFormat > 2 || (!st.colorUpdate && (st.efbPixelFormat != 1 || !st.alphaUpdate))) return;
        const bool dither = st.colorUpdate && st.ditherEnabled && st.efbPixelFormat == 1;
        const int32_t x = dither ? (int32_t)(idx % efbW / internalScale) : 0;
        const int32_t y = dither ? (int32_t)(idx / efbW / internalScale) : 0;
        const uint32_t q = QuantizeEfbColor(efbColor[idx], st.efbPixelFormat, dither, x, y);
        const uint32_t mask = (st.colorUpdate ? 0x00FFFFFFu : 0u) |
                              ((st.efbPixelFormat == 1 ? st.alphaUpdate : st.colorUpdate) ? 0xFF000000u : 0u);
        efbColor[idx] = (efbColor[idx] & ~mask) | (q & mask);
    }

    inline void WriteColorEFB(size_t idx, const QueuedState& st, const uint8_t srcIn[4], uint32_t z24 = 0) {
        if (!st.colorUpdate && st.efbPixelFormat != 1 && st.efbPixelFormat <= 2) return;
        if (!WriteColorEFBRaw(idx, st, srcIn, z24)) return;
        FinishEfbWrite(idx, st);
    }

    inline bool WriteColorEFBRaw(size_t idx, const QueuedState& st, const uint8_t srcIn[4], uint32_t z24 = 0) {
        if (!st.colorUpdate && !st.alphaUpdate) return false;
        uint8_t fogPx[4];
        const uint8_t* src = srcIn;
        if (FogActive(st)) {
            ApplyFog(fogPx, srcIn, st, z24, (uint32_t)(idx % efbW));
            src = fogPx;
        }
        if (!st.blendEnable) {
            if (st.colorUpdate && st.alphaUpdate) { efbColor[idx] = PackRGBA(src); return true; }
            if (st.colorUpdate) {
                efbColor[idx] = (efbColor[idx] & 0xFF000000u) | src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16);
                return true;
            }
        }
        if (st.blendEnable && !st.blendSubtract && st.colorUpdate) {
            const uint32_t a = src[3];
            if (st.srcFactor == 4 && st.dstFactor == 5) { BlendSrcAlphaInvSrcAlpha(efbColor[idx], src, st.alphaUpdate); return true; }
            const uint32_t dstPx = efbColor[idx];
            const uint32_t outA = st.alphaUpdate ? (a << 24) : (dstPx & 0xFF000000u);
            if (st.srcFactor == 1 && st.dstFactor == 5) {
                if (a == 255) { efbColor[idx] = (PackRGBA(src) & 0x00FFFFFFu) | outA; return true; }
                const uint32_t ia = 255u - a;
                const uint32_t qRB = (a == 0) ? (dstPx & 0x00FF00FFu) : Div255_RB((dstPx & 0x00FF00FFu) * ia);
                const uint32_t qG  = (a == 0) ? ((dstPx >> 8) & 0xFFu) : Div255_1(((dstPx >> 8) & 0xFFu) * ia);
                efbColor[idx] = std::min<uint32_t>(src[0] + (qRB & 0xFFu), 255u) |
                                (std::min<uint32_t>(src[1] + qG, 255u) << 8) |
                                (std::min<uint32_t>(src[2] + (qRB >> 16), 255u) << 16) | outA;
                return true;
            }
            if (st.srcFactor == 4 && st.dstFactor == 1) {
                if (a == 0) { if (!st.alphaUpdate) return false; efbColor[idx] = dstPx & 0x00FFFFFFu; return true; }
                const uint32_t qRB = Div255_RB(((uint32_t)src[0] | ((uint32_t)src[2] << 16)) * a);
                const uint32_t qG  = Div255_1((uint32_t)src[1] * a);
                efbColor[idx] = std::min<uint32_t>((qRB & 0xFFu) + (dstPx & 0xFFu), 255u) |
                                (std::min<uint32_t>(qG + ((dstPx >> 8) & 0xFFu), 255u) << 8) |
                                (std::min<uint32_t>((qRB >> 16) + ((dstPx >> 16) & 0xFFu), 255u) << 16) | outA;
                return true;
            }
            if (st.srcFactor == 0 && st.dstFactor == 5) {
                if (a == 0) { if (!st.alphaUpdate) return false; efbColor[idx] = dstPx & 0x00FFFFFFu; return true; }
                if (a == 255) { efbColor[idx] = outA; return true; }
                const uint32_t ia = 255u - a;
                efbColor[idx] = Div255_RB((dstPx & 0x00FF00FFu) * ia) | (Div255_1(((dstPx >> 8) & 0xFFu) * ia) << 8) | outA;
                return true;
            }
            if (st.srcFactor == 0 && st.dstFactor == 2) {
                efbColor[idx] = Div255_1((dstPx & 0xFFu) * src[0]) | (Div255_1(((dstPx >> 8) & 0xFFu) * src[1]) << 8) |
                                (Div255_1(((dstPx >> 16) & 0xFFu) * src[2]) << 16) | outA;
                return true;
            }
            if (st.srcFactor == 1 && st.dstFactor == 1) {
                efbColor[idx] = std::min<uint32_t>(src[0] + (dstPx & 0xFFu), 255u) |
                                (std::min<uint32_t>(src[1] + ((dstPx >> 8) & 0xFFu), 255u) << 8) |
                                (std::min<uint32_t>(src[2] + ((dstPx >> 16) & 0xFFu), 255u) << 16) | outA;
                return true;
            }
        }
        uint32_t dstPx = efbColor[idx];
        uint8_t dst[4] = {(uint8_t)dstPx, (uint8_t)(dstPx >> 8), (uint8_t)(dstPx >> 16), (uint8_t)(dstPx >> 24)};
        if (st.efbPixelFormat == 0 || st.efbPixelFormat == 2) dst[3] = 255;
        uint8_t out[4] = {src[0], src[1], src[2], src[3]};
        if (st.blendEnable) {
            auto Factor = [&](uint8_t f, bool isDst, uint8_t o[3]) {
                const uint8_t* c = isDst ? src : dst;
                if (f <= 1) o[0] = o[1] = o[2] = f ? 255 : 0;
                else if (f == 2) { o[0] = c[0]; o[1] = c[1]; o[2] = c[2]; }
                else if (f == 3) { o[0] = 255 - c[0]; o[1] = 255 - c[1]; o[2] = 255 - c[2]; }
                else { o[0] = o[1] = o[2] = (f == 4) ? src[3] : (f == 5) ? (255 - src[3]) : (f == 6) ? dst[3] : (255 - dst[3]); }
            };
            uint8_t sf[3], df[3]; Factor(st.srcFactor, false, sf); Factor(st.dstFactor, true, df);
            for (int k = 0; k < 3; ++k) {
                int v = st.blendSubtract ? (src[k] * sf[k] - dst[k] * df[k]) : (src[k] * sf[k] + dst[k] * df[k]);
                int q = (v >= 0) ? (int)(((uint64_t)(uint32_t)v * 0x80808081ULL) >> 39) : (v / 255);
                out[k] = (uint8_t)std::clamp(q, 0, 255);
            }
        }
        if (!st.colorUpdate) { out[0] = dst[0]; out[1] = dst[1]; out[2] = dst[2]; }
        if (!st.alphaUpdate) { out[3] = dst[3]; }
        efbColor[idx] = PackRGBA(out);
        return true;
    }

    static WII_FORCEINLINE int64_t FastRoundI64(double x) {
        return (int64_t)(x + (x >= 0.0 ? 0.5 : -0.5));
    }
    static WII_FORCEINLINE int64_t FastFloor64(double x) {
        if (!(x >= -4.5e15 && x <= 4.5e15)) return (int64_t)std::floor(std::isfinite(x) ? std::clamp(x, -4.5e15, 4.5e15) : 0.0);
        int64_t i = (int64_t)x;
        return i - (int64_t)(x < (double)i);
    }
    static WII_FORCEINLINE int64_t FastCeil64(double x) {
        if (!(x >= -4.5e15 && x <= 4.5e15)) return (int64_t)std::ceil(std::isfinite(x) ? std::clamp(x, -4.5e15, 4.5e15) : 0.0);
        int64_t i = (int64_t)x;
        return i + (int64_t)(x > (double)i);
    }
    static WII_FORCEINLINE uint32_t FloatZToZ24(double z) {
        if (!(z > 0.0)) return 0u;
        if (z >= 16777215.0) return 0x00FFFFFFu;
        return (uint32_t)(z + 0.5);
    }

    inline void WritePixelEFB(uint32_t x, uint32_t y, float z, const QueuedState& st, const uint8_t src[4]) {
        if (x >= efbW || y >= efbH) return;
        if (!st.alphaAlways && !AlphaPass(src[3], st)) return;

        size_t idx = (size_t)y * efbW + x;
        const bool needZ = st.zEnable || FogActive(st);
        const uint32_t z24 = needZ ? FloatZToZ24(z) : 0u;
        if (st.zEnable) {
            if (!ZPass24(z24, efbDepth24[idx], st.zFunc)) return;
            if (st.zUpdate) efbDepth24[idx] = z24;
        }
        WriteColorEFB(idx, st, src, z24);
    }

    static bool TryConstColor3(const QueuedState& st, uint8_t sel, uint8_t s, uint8_t out[3]) {
        if (sel >= 2 && sel <= 7) {
            const int32_t* r = st.tevReg[sel >> 1];
            if (sel & 1) { if (!IsByte1(r[3])) return false; out[0] = out[1] = out[2] = (uint8_t)r[3]; return true; }
            if (!IsByte3(r)) return false;
            out[0] = (uint8_t)r[0]; out[1] = (uint8_t)r[1]; out[2] = (uint8_t)r[2]; return true;
        }
        if (sel == 12 || sel == 13 || sel == 15) { out[0] = out[1] = out[2] = (sel == 12 ? 255 : sel == 13 ? 128 : 0); return true; }
        if (sel == 14 && (st.kcsel[s] <= 7 || st.kcsel[s] >= 12) && IsByte3(st.konstResolved[s])) {
            out[0] = (uint8_t)st.konstResolved[s][0]; out[1] = (uint8_t)st.konstResolved[s][1]; out[2] = (uint8_t)st.konstResolved[s][2]; return true;
        }
        return false;
    }
    static bool TryConstAlpha1(const QueuedState& st, uint8_t sel, uint8_t s, uint8_t& out) {
        if (sel >= 1 && sel <= 3 && IsByte1(st.tevReg[sel][3])) { out = (uint8_t)st.tevReg[sel][3]; return true; }
        if (sel == 6 && (st.kasel[s] <= 7 || st.kasel[s] >= 12) && IsByte1(st.konstResolved[s][3])) { out = (uint8_t)st.konstResolved[s][3]; return true; }
        if (sel == 7) { out = 0; return true; }
        return false;
    }
    static inline bool IsPassOp(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t z, uint8_t sel, bool hasOne) {
        return (a == z && b == z && d == sel) || (a == sel && b == z && c == z && d == z) ||
               (hasOne && a == z && d == z && ((b == sel && c == 12) || (b == 12 && c == sel)));
    }
    static inline bool IsMulOp(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t z, uint8_t x, uint8_t y) {
        return a == z && d == z && ((b == x && c == y) || (b == y && c == x));
    }
    static inline bool MatchMulConstC(const QueuedState& st, uint8_t s, uint8_t sel, uint8_t outC[3]) {
        const auto& ts = st.tevStages[s];
        return ts.colorInA == 15 && ts.colorInD == 15 &&
               ((ts.colorInB == sel && TryConstColor3(st, ts.colorInC, s, outC)) ||
                (ts.colorInC == sel && TryConstColor3(st, ts.colorInB, s, outC)));
    }
    static bool MatchAlphaSingle(const QueuedState& st, uint8_t s, bool hasTex, bool hasRas,
                                 uint8_t& mode, uint8_t& c0a, uint8_t& c1a, bool allowLerp) {
        const auto& ts = st.tevStages[s];
        uint8_t a1, a2;
        if (hasTex && IsPassOp(ts.alphaInA, ts.alphaInB, ts.alphaInC, ts.alphaInD, 7, 4, false)) { mode = ALPHA_TEX; return true; }
        if (hasRas && IsPassOp(ts.alphaInA, ts.alphaInB, ts.alphaInC, ts.alphaInD, 7, 5, false)) { mode = ALPHA_RAS; return true; }
        if ((ts.alphaInA == 7 && ts.alphaInB == 7 && TryConstAlpha1(st, ts.alphaInD, s, c0a)) ||
            (ts.alphaInD == 7 && ts.alphaInB == 7 && ts.alphaInC == 7 && TryConstAlpha1(st, ts.alphaInA, s, c0a))) { mode = ALPHA_CONST; return true; }
        if (ts.alphaInA == 7 && ts.alphaInD == 7 && TryConstAlpha1(st, ts.alphaInB, s, a1) && TryConstAlpha1(st, ts.alphaInC, s, a2)) {
            c0a = (uint8_t)Mul255(a1, a2); mode = ALPHA_CONST; return true;
        }
        if (hasTex && hasRas && IsMulOp(ts.alphaInA, ts.alphaInB, ts.alphaInC, ts.alphaInD, 7, 4, 5)) { mode = ALPHA_TEX_MUL_RAS; return true; }
        if (hasTex && ts.alphaInA == 7 && ts.alphaInD == 7 && ((ts.alphaInB == 4 && TryConstAlpha1(st, ts.alphaInC, s, c0a)) || (ts.alphaInC == 4 && TryConstAlpha1(st, ts.alphaInB, s, c0a)))) { mode = ALPHA_TEX_MUL_CONST; return true; }
        if (hasRas && ts.alphaInA == 7 && ts.alphaInD == 7 && ((ts.alphaInB == 5 && TryConstAlpha1(st, ts.alphaInC, s, c0a)) || (ts.alphaInC == 5 && TryConstAlpha1(st, ts.alphaInB, s, c0a)))) { mode = ALPHA_RAS_MUL_CONST; return true; }
        if (allowLerp && hasTex && ts.alphaInD == 7 && ts.alphaInC == 4 && TryConstAlpha1(st, ts.alphaInA, s, c0a) && TryConstAlpha1(st, ts.alphaInB, s, c1a)) { mode = ALPHA_LERP_TEXA; return true; }
        return false;
    }

    static void ClassifyTevFastMode(QueuedState& st, uint8_t nStages) {
        st.tevFastMode = TEV_GENERIC; st.tevFastAlphaMode = ALPHA_TEX;
        st.tevFastTexS0 = 0; st.tevFastTexS1 = 1; st.tevFastFlags = 0; st.tevFastSub = 0;
        std::memset(st.tevFastC0, 0, 4); std::memset(st.tevFastC1, 0, 4); std::memset(st.tevFastC2, 0, 4);
        if (st.hasIndirect) return;
        if (nStages == 0) { for (int k = 0; k < 4; ++k) st.tevFastC0[k] = (uint8_t)std::clamp(st.tevReg[0][k], 0, 255); st.tevFastMode = TEV_CONST; return; }
        if (!st.hasAnyTex && !st.needRas) { const int32_t zr[4] = {}; EvaluateTEVGeneric(st, zr, zr, [](uint8_t) -> uint32_t { return 0xFFFFFFFFu; }, st.tevFastC0); st.tevFastMode = TEV_CONST; return; }
        if (!st.identitySwaps) return;

        auto PassC = [](const TEVStage& ts, uint8_t sel) { return IsPassOp(ts.colorInA, ts.colorInB, ts.colorInC, ts.colorInD, 15, sel, true); };
        auto MulC = [](const TEVStage& ts, uint8_t a, uint8_t b) { return IsMulOp(ts.colorInA, ts.colorInB, ts.colorInC, ts.colorInD, 15, a, b); };
        if (nStages == 1) {
            const auto& s0 = st.tevStages[0];
            const bool hasTex0 = st.stageInfo[0].readsTex, hasRas0 = (s0.rasChan != 7);
            if (!IsStdStage(s0)) return;
            if (hasRas0 && PassC(s0, 10) && IsPassOp(s0.alphaInA, s0.alphaInB, s0.alphaInC, s0.alphaInD, 7, 5, false)) { st.tevFastMode = TEV_PASS_RAS; return; }
            if (!hasTex0) return;
            if (PassC(s0, 8) && IsPassOp(s0.alphaInA, s0.alphaInB, s0.alphaInC, s0.alphaInD, 7, 4, false)) { st.tevFastMode = TEV_REPLACE_TEX; return; }
            if (!MatchAlphaSingle(st, 0, true, hasRas0, st.tevFastAlphaMode, st.tevFastC0[3], st.tevFastC1[3], true)) return;
            if (PassC(s0, 8)) { st.tevFastMode = TEV_TEX_ONLY_COLOR; return; }
            if (hasRas0 && MulC(s0, 8, 10)) { st.tevFastMode = TEV_TEX_MUL_RAS; return; }
            if (MatchMulConstC(st, 0, 8, st.tevFastC0)) { st.tevFastMode = TEV_TEX_MUL_CONST; return; }
            if (s0.colorInD == 15 && (s0.colorInC == 8 || s0.colorInC == 9) &&
                TryConstColor3(st, s0.colorInA, 0, st.tevFastC0) && TryConstColor3(st, s0.colorInB, 0, st.tevFastC1)) {
                st.tevFastMode = TEV_TEX_LERP_CONST; st.tevFastFlags = (s0.colorInC == 9) ? 1 : 0;
            }
            return;
        }
        if (nStages == 4) {
            const auto &s0 = st.tevStages[0], &s1 = st.tevStages[1], &s2 = st.tevStages[2], &s3 = st.tevStages[3];
            if (!IsStdStage(s0) || !IsStdStage(s1) || !IsStdStage(s2) || !IsStdStage(s3)) return;
            if (!st.stageInfo[0].readsTex || !st.stageInfo[1].readsTex || st.stageInfo[2].readsTex || st.stageInfo[3].readsTex) return;
            if (s0.colorInA == 8 && s0.colorInB == 9 && s0.colorInD == 15 &&
                s1.colorInA == 0 && s1.colorInB == 8 && s1.colorInD == 15 &&
                s2.colorInA == 15 && s2.colorInD == 15 && s3.colorInA == 15 &&
                IsPassOp(s1.alphaInA, s1.alphaInB, s1.alphaInC, s1.alphaInD, 7, 4, false) &&
                TryConstColor3(st, s0.colorInC, 0, st.tevFastC0) &&
                TryConstColor3(st, s1.colorInC, 1, st.tevFastC1) &&
                TryConstColor3(st, s3.colorInD, 3, st.tevFastC4) &&
                ((s2.colorInB == 0 && TryConstColor3(st, s2.colorInC, 2, st.tevFastC2)) ||
                 (s2.colorInC == 0 && TryConstColor3(st, s2.colorInB, 2, st.tevFastC2))) &&
                ((s3.colorInB == 0 && TryConstColor3(st, s3.colorInC, 3, st.tevFastC3)) ||
                 (s3.colorInC == 0 && TryConstColor3(st, s3.colorInB, 3, st.tevFastC3)))) {
                uint8_t a1 = 255, a2 = 255;
                bool okA1 = IsPassOp(s2.alphaInA, s2.alphaInB, s2.alphaInC, s2.alphaInD, 7, 0, false) ||
                            (s2.alphaInA == 7 && s2.alphaInD == 7 &&
                             ((s2.alphaInB == 0 && TryConstAlpha1(st, s2.alphaInC, 2, a1)) ||
                              (s2.alphaInC == 0 && TryConstAlpha1(st, s2.alphaInB, 2, a1))));
                bool okA2 = IsPassOp(s3.alphaInA, s3.alphaInB, s3.alphaInC, s3.alphaInD, 7, 0, false) ||
                            (s3.alphaInA == 7 && s3.alphaInD == 7 &&
                             ((s3.alphaInB == 0 && TryConstAlpha1(st, s3.alphaInC, 3, a2)) ||
                              (s3.alphaInC == 0 && TryConstAlpha1(st, s3.alphaInB, 3, a2))));
                if (okA1 && okA2) {
                    st.tevFastMode = TEV_LERP2_MUL_ADD;
                    st.tevFastAlphaMode = ALPHA_TEX_CONST2;
                    st.tevFastC0[3] = a1; st.tevFastC1[3] = a2;
                    st.tevFastTexS0 = 0; st.tevFastTexS1 = 1;
                    return;
                }
            }
            return;
        }
        if (nStages != 2) return;
        const auto &s0 = st.tevStages[0], &s1 = st.tevStages[1];
        if (!IsStdStage(s0) || !IsStdStage(s1)) return;
        const bool hasTex0 = st.stageInfo[0].readsTex, hasTex1 = st.stageInfo[1].readsTex, hasRas0 = (s0.rasChan != 7), hasRas1 = (s1.rasChan != 7);
        uint8_t a0Mode = 0, a1Mode = 0, a1c0 = 0, a1c1 = 0, cbA = 0;
        if (!MatchAlphaSingle(st, 0, hasTex0, hasRas0, a0Mode, st.tevFastC0[3], st.tevFastC1[3], !hasTex1)) return;
        bool useTex1Alpha = false;
        if (IsPassOp(s1.alphaInA, s1.alphaInB, s1.alphaInC, s1.alphaInD, 7, 0, false)) { st.tevFastAlphaMode = a0Mode; }
        else if (MatchAlphaSingle(st, 1, hasTex1, hasRas1, a1Mode, a1c0, a1c1, false)) {
            st.tevFastAlphaMode = a1Mode;
            if (a1Mode == ALPHA_CONST || a1Mode == ALPHA_TEX_MUL_CONST || a1Mode == ALPHA_RAS_MUL_CONST) st.tevFastC0[3] = a1c0;
            useTex1Alpha = (a1Mode == ALPHA_TEX || a1Mode == ALPHA_TEX_MUL_RAS || a1Mode == ALPHA_TEX_MUL_CONST);
        } else if (s1.alphaInA == 7 && s1.alphaInD == 7 &&
                   ((s1.alphaInB == 0 && TryConstAlpha1(st, s1.alphaInC, 1, cbA)) || (s1.alphaInC == 0 && TryConstAlpha1(st, s1.alphaInB, 1, cbA)))) {
            if (a0Mode == ALPHA_TEX) { st.tevFastAlphaMode = ALPHA_TEX_MUL_CONST; st.tevFastC0[3] = cbA; }
            else if (a0Mode == ALPHA_RAS) { st.tevFastAlphaMode = ALPHA_RAS_MUL_CONST; st.tevFastC0[3] = cbA; }
            else if (a0Mode == ALPHA_CONST) { st.tevFastAlphaMode = ALPHA_CONST; st.tevFastC0[3] = (uint8_t)Mul255(st.tevFastC0[3], cbA); }
            else if (a0Mode == ALPHA_TEX_MUL_RAS) { st.tevFastAlphaMode = ALPHA_TEX_RAS_CONST; st.tevFastC0[3] = cbA; }
            else if (a0Mode == ALPHA_TEX_MUL_CONST) { st.tevFastAlphaMode = ALPHA_TEX_CONST2; st.tevFastC1[3] = cbA; }
            else if (a0Mode == ALPHA_RAS_MUL_CONST) { st.tevFastAlphaMode = ALPHA_RAS_CONST2; st.tevFastC1[3] = cbA; }
            else if (a0Mode == ALPHA_LERP_TEXA) { st.tevFastAlphaMode = ALPHA_LERP_TEXA_CONST; st.tevFastC2[3] = cbA; }
            else return;
        } else if (hasRas1 && IsMulOp(s1.alphaInA, s1.alphaInB, s1.alphaInC, s1.alphaInD, 7, 0, 5)) {
            if (a0Mode == ALPHA_TEX) st.tevFastAlphaMode = ALPHA_TEX_MUL_RAS;
            else if (a0Mode == ALPHA_CONST) st.tevFastAlphaMode = ALPHA_RAS_MUL_CONST;
            else if (a0Mode == ALPHA_TEX_MUL_CONST) st.tevFastAlphaMode = ALPHA_TEX_CONST_RAS;
            else if (a0Mode == ALPHA_LERP_TEXA) st.tevFastAlphaMode = ALPHA_LERP_TEXA_RAS;
            else return;
        } else if (hasTex1 && IsMulOp(s1.alphaInA, s1.alphaInB, s1.alphaInC, s1.alphaInD, 7, 0, 4) && a0Mode <= ALPHA_RAS_MUL_CONST) {
            st.tevFastAlphaMode = ALPHA_DUAL_TEX_MUL; st.tevFastSub = a0Mode;
        } else return;

        if (hasTex0 && !hasTex1) {
            if (PassC(s0, 8)) {
                if (PassC(s1, 0)) {
                    if (st.tevFastAlphaMode == ALPHA_TEX) { st.tevFastMode = TEV_REPLACE_TEX; return; }
                    st.tevFastC0[0] = st.tevFastC0[1] = st.tevFastC0[2] = 255; st.tevFastMode = TEV_TEX_MUL_CONST; return;
                }
                if (hasRas1 && MulC(s1, 0, 10)) { st.tevFastMode = TEV_TEX_MUL_RAS; return; }
                if (MatchMulConstC(st, 1, 0, st.tevFastC0)) { st.tevFastMode = TEV_TEX_MUL_CONST; return; }
            } else if (hasRas0 && MulC(s0, 8, 10)) {
                if (PassC(s1, 0)) { st.tevFastMode = TEV_TEX_MUL_RAS; return; }
                if (MatchMulConstC(st, 1, 0, st.tevFastC0)) { st.tevFastMode = TEV_TEX_MUL_RAS_CONST; return; }
            } else if (MatchMulConstC(st, 0, 8, st.tevFastC0)) {
                if (PassC(s1, 0)) { st.tevFastMode = TEV_TEX_MUL_CONST; return; }
                if (MatchMulConstC(st, 1, 0, st.tevFastC1)) { st.tevFastMode = TEV_TEX_MUL_CONST; st.tevFastFlags = 1; return; }
                if (hasRas1 && MulC(s1, 0, 10)) { st.tevFastMode = TEV_TEX_MUL_RAS_CONST; st.tevFastFlags = 1; return; }
            } else if (s0.colorInD == 15 && (s0.colorInC == 8 || s0.colorInC == 9) &&
                       TryConstColor3(st, s0.colorInA, 0, st.tevFastC0) && TryConstColor3(st, s0.colorInB, 0, st.tevFastC1)) {
                const uint8_t bf = (s0.colorInC == 9) ? 1 : 0;
                if (PassC(s1, 0)) { st.tevFastMode = TEV_TEX_LERP_CONST; st.tevFastFlags = bf; return; }
                if (hasRas1 && MulC(s1, 0, 10)) { st.tevFastMode = TEV_TEX_LERP_CONST; st.tevFastFlags = bf | 2; return; }
                if (MatchMulConstC(st, 1, 0, st.tevFastC2)) { st.tevFastMode = TEV_TEX_LERP_CONST; st.tevFastFlags = bf | 4; return; }
            }
            if (s1.colorInA == 15 && TryConstColor3(st, s1.colorInD, 1, st.tevFastC2) &&
                ((s1.colorInB == 0 && TryConstColor3(st, s1.colorInC, 1, st.tevFastC1)) ||
                 (s1.colorInC == 0 && TryConstColor3(st, s1.colorInB, 1, st.tevFastC1)))) {
                if (PassC(s0, 8)) {
                    std::memcpy(st.tevFastC0, st.tevFastC1, 3);
                    st.tevFastMode = TEV_TEX_MUL_ADD_CONST; st.tevFastFlags = 0; return;
                }
                if (MatchMulConstC(st, 0, 8, st.tevFastC0)) {
                    st.tevFastMode = TEV_TEX_MUL_ADD_CONST; st.tevFastFlags = 1; return;
                }
            }
        } else if (hasTex0 && hasTex1) {
            if (st.tevFastAlphaMode >= ALPHA_LERP_TEXA && st.tevFastAlphaMode <= ALPHA_LERP_TEXA_RAS) return;
            uint8_t s0M = PassC(s0, 8) ? 0 : (hasRas0 && MulC(s0, 8, 10)) ? 1 : MatchMulConstC(st, 0, 8, st.tevFastC0) ? 2 : 255;
            if (s0M == 255) return;
            for (uint8_t t1 = 8; t1 <= 9; ++t1) {
                uint8_t op = MulC(s1, 0, t1) ? 0 :
                             (s1.colorInD == 15 && s1.colorInC == t1 && s1.colorInA == 0 && TryConstColor3(st, s1.colorInB, 1, st.tevFastC1)) ? 1 :
                             (s1.colorInD == 15 && s1.colorInC == t1 && s1.colorInB == 0 && TryConstColor3(st, s1.colorInA, 1, st.tevFastC1)) ? 2 :
                             (s1.colorInA == 15 && s1.colorInD == 0 && ((s1.colorInB == 12 && s1.colorInC == t1) || (s1.colorInC == 12 && s1.colorInB == t1))) ? 3 : 255;
                if (op != 255) {
                    st.tevFastMode = TEV_DUAL_TEX_MOD;
                    st.tevFastFlags = s0M | (uint8_t)(op << 2) | (uint8_t)(t1 == 9 ? 16 : 0) | (uint8_t)(useTex1Alpha ? 32 : 0);
                    return;
                }
            }
        } else if (!hasTex0 && hasTex1) {
            st.tevFastTexS0 = 1;
            if (hasRas0 && PassC(s0, 10) && MulC(s1, 0, 8)) { st.tevFastMode = TEV_TEX_MUL_RAS; return; }
            uint8_t ca[3], cb[3];
            bool okC = (s0.colorInA == 15 && s0.colorInB == 15 && TryConstColor3(st, s0.colorInD, 0, st.tevFastC0)) ||
                       (s0.colorInD == 15 && s0.colorInB == 15 && s0.colorInC == 15 && TryConstColor3(st, s0.colorInA, 0, st.tevFastC0));
            if (!okC && s0.colorInA == 15 && s0.colorInD == 15 && TryConstColor3(st, s0.colorInB, 0, ca) && TryConstColor3(st, s0.colorInC, 0, cb)) {
                for (int k = 0; k < 3; ++k) st.tevFastC0[k] = (uint8_t)Mul255(ca[k], cb[k]);
                okC = true;
            }
            if (okC && MulC(s1, 0, 8)) st.tevFastMode = TEV_TEX_MUL_CONST;
            else if (okC && PassC(s1, 8)) {
                if (useTex1Alpha && st.tevFastAlphaMode == ALPHA_TEX) st.tevFastMode = TEV_REPLACE_TEX;
                else { st.tevFastC0[0] = st.tevFastC0[1] = st.tevFastC0[2] = 255; st.tevFastMode = TEV_TEX_MUL_CONST; }
            }
        }
    }

    template <typename IsByteFn>
    static inline uint8_t ClassifyOpTag(uint8_t inA, uint8_t inB, uint8_t inC, uint8_t inD,
                                        uint8_t bias, uint8_t op, uint8_t scale, uint8_t clamp,
                                        uint8_t zSel, IsByteFn&& isByte) {
        if (bias != 0 || op != 0 || scale != 0 || clamp != 1) return TEVOP_GENERIC;
        if (inA == zSel && ((inB == zSel && inD == zSel) || (inC == zSel && inD == zSel))) return TEVOP_ZERO;
        if (inA == zSel && inB == zSel && isByte(inD)) return TEVOP_COPY_D;
        if (inA == zSel && inD == zSel && isByte(inB) && isByte(inC)) return TEVOP_MUL_BC;
        if (inD == zSel && isByte(inA) && isByte(inB) && isByte(inC)) return TEVOP_LERP;
        return TEVOP_FULL_CLAMP;
    }

    WII_NOINLINE void BuildQueuedState(QueuedState& st, const CachedTexture* const* preTex = nullptr,
                                       const CachedTexture* const* preIndTex = nullptr) {
        const int32_t ss = (int32_t)internalScale;
        st.scissorX0 = scissorX0 * ss; st.scissorY0 = scissorY0 * ss;
        st.scissorX1 = scissorX1 * ss; st.scissorY1 = scissorY1 * ss;
        st.activeTevStages = activeTevStages; st.numTexGens = numTexGens;
        st.zEnable = zEnable; st.zUpdate = zUpdate; st.zFunc = zFunc;
        st.blendEnable = blendEnable; st.colorUpdate = colorUpdate; st.alphaUpdate = alphaUpdate;
        st.efbPixelFormat = efbPixelFormat; st.ditherEnabled = ditherEnabled;
        st.srcFactor = srcFactor; st.dstFactor = dstFactor; st.blendSubtract = blendSubtract;
        st.alphaComp0 = alphaComp0; st.alphaComp1 = alphaComp1; st.alphaLogic = alphaLogic;
        st.alphaRef0 = alphaRef0; st.alphaRef1 = alphaRef1;
        st.fogA = fogA; st.fogC = fogC; st.fogBMag = fogBMag; st.fogBShft = fogBShft;
        st.fogProj = fogProj; st.fogFsel = fogFsel;
        std::memcpy(st.fogColor, fogColor, 3);
        st.fogRangeEnabled = fogRangeEnabled;
        if (fogRangeEnabled) {
            const float ssc = (float)(fogRangeCenterReg - 342) / (2.0f * vpHalfW);
            st.fogRangeCenter = ssc * 2.0f - 1.0f;
            st.fogRangeW = vpHalfW * 2.0f * (float)internalScale;
            std::memcpy(st.fogRangeK, fogRangeK, sizeof(fogRangeK));
        }
        bool c0A = (alphaComp0 == 7), c1A = (alphaComp1 == 7), c0N = (alphaComp0 == 0), c1N = (alphaComp1 == 0);
        st.alphaAlways = (alphaLogic == 0) ? (c0A && c1A) : (alphaLogic == 1) ? (c0A || c1A) :
                         (alphaLogic == 2) ? ((c0A && c1N) || (c0N && c1A)) : ((c0A && c1A) || (c0N && c1N));
        st.alphaSimpleGt = false;
        st.alphaGtThresh = 0;
        if (!st.alphaAlways) {
            auto MatchGt = [&](uint8_t comp, uint8_t ref, uint8_t otherComp) -> bool {
                const bool singleExpr = (alphaLogic == 1 && otherComp == 0) || (alphaLogic == 0 && otherComp == 7);
                if (!singleExpr) return false;
                if (comp == 4) { st.alphaSimpleGt = true; st.alphaGtThresh = ref; return true; }
                if (comp == 6 && ref > 0) { st.alphaSimpleGt = true; st.alphaGtThresh = ref - 1; return true; }
                return false;
            };
            if (!MatchGt(alphaComp0, alphaRef0, alphaComp1)) MatchGt(alphaComp1, alphaRef1, alphaComp0);
        }
        int zMode = -1;
        if (!st.zEnable || (st.zFunc == 7 && !st.zUpdate)) zMode = 0;
        else if (st.zFunc == 7 && st.zUpdate) zMode = 1;
        else if (st.zFunc == 3 && st.zUpdate) zMode = 2;
        else if (st.zFunc == 3 && !st.zUpdate) zMode = 3;
        const bool fastBlend = !st.blendEnable || (!st.blendSubtract && st.srcFactor == 4 && st.dstFactor == 5);
        st.peFastKind = (!FogActive(st) && zMode >= 0 && st.colorUpdate && st.alphaUpdate && fastBlend && (st.alphaAlways || st.alphaSimpleGt))
                        ? (uint8_t)((zMode << 2) | (st.blendEnable ? 2 : 0) | (!st.alphaAlways ? 1 : 0))
                        : (!FogActive(st) && zMode == 1 && !st.colorUpdate && st.alphaUpdate && (st.alphaAlways || st.alphaSimpleGt))
                        ? (st.alphaAlways ? (uint8_t)PE_ALPHA_ZALW : (uint8_t)PE_ALPHA_ZALW_AT)
                        : PE_GENERIC;

        std::memcpy(st.tevStages, tevStages, sizeof(tevStages)); std::memcpy(st.tevReg, tevReg, sizeof(tevReg));
        std::memcpy(st.tevKonst, tevKonst, sizeof(tevKonst)); std::memcpy(st.kSelRaw, kSelRaw, sizeof(kSelRaw));
        std::memcpy(st.swapTable, swapTable, sizeof(swapTable)); std::memcpy(st.textures, textures, sizeof(textures));
        st.textureFilterEnabled = bilinearFilterEnabled;
        st.anyMip = false;
        st.numIndStages = std::min<uint8_t>(numIndStages, 4);
        st.indIMask = indIMask;
        std::memcpy(st.indStages, indStages, sizeof(indStages));
        std::memcpy(st.indMtx, indMtx, sizeof(indMtx));

        const uint8_t nStages = std::min<uint8_t>(activeTevStages, 16);
        st.hasIndirect = false;
        uint8_t indUsedMask = 0;
        if (st.numIndStages > 0) {
            for (uint8_t s = 0; s < nStages; ++s) {
                const auto& ts = tevStages[s];
                if (StageUsesIndirect(ts) || ts.rasChan == 5 || ts.rasChan == 6) st.hasIndirect = true;
                if (ts.indStage < st.numIndStages && (ts.indMtxSel != 0 || ts.indAlphaSel != 0)) {
                    indUsedMask |= (uint8_t)(1u << ts.indStage);
                }
            }
        }
        auto IsIdSwap = [&](uint8_t i) { const uint8_t* w = swapTable[i & 3]; return w[0] == 0 && w[1] == 1 && w[2] == 2 && w[3] == 3; };
        st.identitySwaps = true;
        for (uint8_t s = 0; s < nStages; ++s) {
            if ((tevStages[s].texEnable && !IsIdSwap(tevStages[s].tswap)) ||
                (tevStages[s].rasChan != 7 && !IsIdSwap(tevStages[s].rswap))) { st.identitySwaps = false; break; }
        }
        st.hasAnyTex = st.needRas = st.needRas1 = st.usesRegs123 = false;
        st.usedTcMask = st.singleTexCoord = st.texStageCount = 0;
        st.singleTexPtr = nullptr; st.singleTexWrapS = st.singleTexWrapT = 0;
        st.singleTexBilinear = false;
        st.singleTexMagFilter = st.singleTexMinFilter = st.singleTexMipmapFilter = 0;
        st.singleTexDiagLod = false; st.singleTexLodBias = 0; st.singleTexMaxAniso = 0; st.singleTexLodClamp = false;
        st.singleTexMinLod = st.singleTexMaxLod = 0;
        bool singleTexOk = true, regByteC[4], regByteA[4];
        for (int r = 0; r < 4; ++r) { regByteC[r] = IsByte3(tevReg[r]); regByteA[r] = IsByte1(tevReg[r][3]); }

        for (uint8_t s = 0; s < 16; ++s) {
            uint32_t kraw = kSelRaw[s >> 1];
            st.kcsel[s] = (s & 1) ? ((kraw >> 14) & 0x1F) : ((kraw >> 4) & 0x1F);
            st.kasel[s] = (s & 1) ? ((kraw >> 19) & 0x1F) : ((kraw >> 9) & 0x1F);
            st.konstResolved[s][0] = GetKonstComp(st, st.kcsel[s], 0); st.konstResolved[s][1] = GetKonstComp(st, st.kcsel[s], 1);
            st.konstResolved[s][2] = GetKonstComp(st, st.kcsel[s], 2); st.konstResolved[s][3] = GetKonstComp(st, st.kasel[s], 3);
            st.stageTex[s] = (s < nStages && tevStages[s].texEnable)
                ? (preTex ? preTex[s] : &GetDecodedTexture(tevStages[s].texMap)) : nullptr;
            if (s >= nStages) { st.stageInfo[s] = {}; continue; }

            const auto& ts = tevStages[s];
            auto& info = st.stageInfo[s];
            const bool cNoC = (ts.colorInA == 15 && ts.colorInB == 15 && ts.colorBias != 3);
            const bool aNoC = (ts.alphaInA == 7 && ts.alphaInB == 7 && ts.alphaBias != 3);
            auto UsesC = [&](uint8_t x) { return ts.colorInA == x || ts.colorInB == x || (!cNoC && ts.colorInC == x) || ts.colorInD == x; };
            auto UsesA = [&](uint8_t x) { return ts.alphaInA == x || ts.alphaInB == x || (!aNoC && ts.alphaInC == x) || ts.alphaInD == x; };
            info.readsTex = (st.stageTex[s] != nullptr) && (UsesC(8) || UsesC(9) || UsesA(4));
            info.readsRas = (ts.rasChan != 7) && (UsesC(10) || UsesC(11) || UsesA(5));
            if (info.readsRas) st.needRas = true;
            if (info.readsRas && ts.rasChan == 1) st.needRas1 = true;
            if ((ts.colorRegId & 3) || (ts.alphaRegId & 3) ||
                (ts.colorInA >= 2 && ts.colorInA <= 7) || (ts.colorInB >= 2 && ts.colorInB <= 7) ||
                (ts.colorInC >= 2 && ts.colorInC <= 7) || (ts.colorInD >= 2 && ts.colorInD <= 7) ||
                (ts.alphaInA >= 1 && ts.alphaInA <= 3) || (ts.alphaInB >= 1 && ts.alphaInB <= 3) ||
                (ts.alphaInC >= 1 && ts.alphaInC <= 3) || (ts.alphaInD >= 1 && ts.alphaInD <= 3)) st.usesRegs123 = true;

            info.cOpTag = ClassifyOpTag(ts.colorInA, ts.colorInB, ts.colorInC, ts.colorInD, ts.colorBias, ts.colorOp, ts.colorScale, ts.colorClamp, 15, [&](uint8_t sel) {
                if (sel == 0) return regByteC[0]; if (sel == 1) return regByteA[0];
                if (sel >= 2 && sel <= 7) return (sel & 1) ? regByteA[sel >> 1] : regByteC[sel >> 1];
                if (sel == 10) return ts.rasChan != 7 || regByteC[0]; if (sel == 11) return ts.rasChan != 7 || regByteA[0];
                return sel != 14 || ((st.kcsel[s] <= 7 || st.kcsel[s] >= 12) && IsByte3(st.konstResolved[s]));
            });
            info.aOpTag = ClassifyOpTag(ts.alphaInA, ts.alphaInB, ts.alphaInC, ts.alphaInD, ts.alphaBias, ts.alphaOp, ts.alphaScale, ts.alphaClamp, 7, [&](uint8_t sel) {
                if (sel <= 3) return regByteA[sel];
                if (sel == 5) return ts.rasChan != 7 || regByteA[0];
                return sel != 6 || ((st.kasel[s] <= 7 || st.kasel[s] >= 12) && IsByte1(st.konstResolved[s][3]));
            });
            regByteC[ts.colorRegId & 3] = (ts.colorClamp == 1); regByteA[ts.alphaRegId & 3] = (ts.alphaClamp == 1);
            if (info.readsTex) {
                st.hasAnyTex = true; st.texStageIdx[st.texStageCount++] = s;
                const uint8_t tc = ts.texCoord & 7; st.usedTcMask |= (uint8_t)(1u << tc);
                const auto& tx = textures[ts.texMap & 7];
                const bool txBilinear = bilinearFilterEnabled && ((tx.magFilter != 0) || (tx.minFilter != 0));
                if (bilinearFilterEnabled && tx.mipmapFilter != 0) st.anyMip = true;
                if (!st.singleTexPtr) {
                    st.singleTexPtr = st.stageTex[s]; st.singleTexCoord = tc;
                    st.singleTexWrapS = tx.wrapS; st.singleTexWrapT = tx.wrapT; st.singleTexBilinear = txBilinear;
                    st.singleTexMagFilter = tx.magFilter; st.singleTexMinFilter = tx.minFilter;
                    st.singleTexMipmapFilter = tx.mipmapFilter; st.singleTexDiagLod = tx.diagLod;
                    st.singleTexLodBias = tx.lodBias; st.singleTexMaxAniso = tx.maxAniso;
                    st.singleTexLodClamp = tx.lodClamp; st.singleTexMinLod = tx.minLod; st.singleTexMaxLod = tx.maxLod;
                } else if (st.singleTexPtr != st.stageTex[s] || st.singleTexCoord != tc ||
                           st.singleTexWrapS != tx.wrapS || st.singleTexWrapT != tx.wrapT ||
                           st.singleTexBilinear != txBilinear || st.singleTexMagFilter != tx.magFilter ||
                           st.singleTexMinFilter != tx.minFilter || st.singleTexMipmapFilter != tx.mipmapFilter ||
                           st.singleTexDiagLod != tx.diagLod || st.singleTexLodBias != tx.lodBias ||
                           st.singleTexMaxAniso != tx.maxAniso || st.singleTexLodClamp != tx.lodClamp ||
                           st.singleTexMinLod != tx.minLod || st.singleTexMaxLod != tx.maxLod) {
                    singleTexOk = false;
                }
            } else if (st.hasIndirect && (ts.texEnable || StageUsesIndirect(ts))) {
                st.usedTcMask |= (uint8_t)(1u << (ts.texCoord & 7));
            }
        }
        for (uint8_t b = 0; b < 4; ++b) {
            const bool needB = (b < st.numIndStages) && (indUsedMask & (1u << b)) && (indIMask & (1u << indStages[b].texMap));
            st.indTex[b] = needB ? (preIndTex ? preIndTex[b] : &GetDecodedTexture(indStages[b].texMap)) : nullptr;
            if (needB) {
                st.usedTcMask |= (uint8_t)(1u << (indStages[b].texCoord & 7));
                st.hasAnyTex = true;
                if (bilinearFilterEnabled && textures[indStages[b].texMap & 7].mipmapFilter != 0) st.anyMip = true;
            }
        }
        if (!singleTexOk || !st.hasAnyTex || st.hasIndirect) st.singleTexPtr = nullptr;
        ClassifyTevFastMode(st, nStages);
        if (st.needRas1) st.tevFastMode = TEV_GENERIC;
        if (pendingStates.size() <= 4096) {
            static std::atomic<uint32_t> s_peLogCnt{0}, s_tevLogCnt{0};
            static uint64_t s_seenPe[32]{};
            static uint64_t s_seenTev[32]{};
            if (onDebugLog && st.peFastKind == PE_GENERIC && s_peLogCnt.load(std::memory_order_relaxed) < 12) {
                uint64_t pk = (uint64_t)st.zEnable | ((uint64_t)st.zFunc << 1) | ((uint64_t)st.zUpdate << 4) |
                              ((uint64_t)st.blendEnable << 5) | ((uint64_t)st.srcFactor << 6) | ((uint64_t)st.dstFactor << 9) |
                              ((uint64_t)st.blendSubtract << 12) | ((uint64_t)st.colorUpdate << 13) | ((uint64_t)st.alphaUpdate << 14) |
                              ((uint64_t)st.alphaAlways << 15) | ((uint64_t)st.alphaComp0 << 16) | ((uint64_t)st.alphaRef0 << 20) |
                              ((uint64_t)st.alphaComp1 << 28) | ((uint64_t)st.alphaRef1 << 32) | ((uint64_t)st.alphaLogic << 40);
                uint32_t c = s_peLogCnt.load(std::memory_order_relaxed);
                bool found = false;
                for (uint32_t i = 0; i < c; ++i) if (s_seenPe[i] == pk) { found = true; break; }
                if (!found && c < 12) {
                    uint32_t slot = s_peLogCnt.fetch_add(1);
                    if (slot < 12) {
                        s_seenPe[slot] = pk;
                        char lb[256];
                        std::snprintf(lb, sizeof(lb), "[PE-GEN #%u] zEn=%d zF=%u zUp=%d bld=%d src=%u dst=%u sub=%d colU=%d alpU=%d alpAlw=%d a0=(%u,%u) a1=(%u,%u) op=%u",
                            slot, st.zEnable, st.zFunc, st.zUpdate, st.blendEnable, st.srcFactor, st.dstFactor, st.blendSubtract,
                            st.colorUpdate, st.alphaUpdate, st.alphaAlways, st.alphaComp0, st.alphaRef0, st.alphaComp1, st.alphaRef1, st.alphaLogic);
                        onDebugLog(lb);
                    }
                }
            }
            if (onDebugLog && st.tevFastMode == TEV_GENERIC && s_tevLogCnt.load(std::memory_order_relaxed) < 12) {
                uint64_t tk = nStages | ((uint64_t)st.identitySwaps << 5);
                for (uint8_t s = 0; s < std::min<uint8_t>(nStages, 4); ++s) {
                    const auto& ts = st.tevStages[s];
                    tk ^= ((uint64_t)ts.colorInA | ((uint64_t)ts.colorInB << 4) | ((uint64_t)ts.colorInC << 8) | ((uint64_t)ts.colorInD << 12) |
                           ((uint64_t)ts.alphaInA << 16) | ((uint64_t)ts.alphaInB << 19) | ((uint64_t)ts.alphaInC << 22) | ((uint64_t)ts.alphaInD << 25) |
                           ((uint64_t)ts.texEnable << 28) | ((uint64_t)ts.rasChan << 29)) * (0x9E3779B97F4A7C15ULL + s);
                }
                uint32_t c = s_tevLogCnt.load(std::memory_order_relaxed);
                bool found = false;
                for (uint32_t i = 0; i < c; ++i) if (s_seenTev[i] == tk) { found = true; break; }
                if (!found && c < 12) {
                    uint32_t slot = s_tevLogCnt.fetch_add(1);
                    if (slot < 12) {
                        s_seenTev[slot] = tk;
                        char lb[512];
                        std::snprintf(lb, sizeof(lb), "[TEV-GEN #%u] n=%u idSw=%d s0:tx=%d ras=%u C=(%u,%u,%u,%u b%u o%u s%u c%u r%u) A=(%u,%u,%u,%u b%u o%u s%u c%u r%u) kc=%u ka=%u",
                            slot, nStages, st.identitySwaps, st.tevStages[0].texEnable, st.tevStages[0].rasChan,
                            st.tevStages[0].colorInA, st.tevStages[0].colorInB, st.tevStages[0].colorInC, st.tevStages[0].colorInD,
                            st.tevStages[0].colorBias, st.tevStages[0].colorOp, st.tevStages[0].colorScale, st.tevStages[0].colorClamp, st.tevStages[0].colorRegId,
                            st.tevStages[0].alphaInA, st.tevStages[0].alphaInB, st.tevStages[0].alphaInC, st.tevStages[0].alphaInD,
                            st.tevStages[0].alphaBias, st.tevStages[0].alphaOp, st.tevStages[0].alphaScale, st.tevStages[0].alphaClamp, st.tevStages[0].alphaRegId,
                            st.kcsel[0], st.kasel[0]);
                        onDebugLog(lb);
                        for (uint8_t si = 1; si < std::min<uint8_t>(nStages, 4); ++si) {
                            std::snprintf(lb, sizeof(lb), "  [TEV-GEN #%u s%u] tx=%d ras=%u C=(%u,%u,%u,%u b%u o%u s%u c%u r%u) A=(%u,%u,%u,%u b%u o%u s%u c%u r%u) kc=%u ka=%u",
                                slot, si, st.tevStages[si].texEnable, st.tevStages[si].rasChan,
                                st.tevStages[si].colorInA, st.tevStages[si].colorInB, st.tevStages[si].colorInC, st.tevStages[si].colorInD,
                                st.tevStages[si].colorBias, st.tevStages[si].colorOp, st.tevStages[si].colorScale, st.tevStages[si].colorClamp, st.tevStages[si].colorRegId,
                                st.tevStages[si].alphaInA, st.tevStages[si].alphaInB, st.tevStages[si].alphaInC, st.tevStages[si].alphaInD,
                                st.tevStages[si].alphaBias, st.tevStages[si].alphaOp, st.tevStages[si].alphaScale, st.tevStages[si].alphaClamp, st.tevStages[si].alphaRegId,
                                st.kcsel[si], st.kasel[si]);
                            onDebugLog(lb);
                        }
                    }
                }
            }
        }
    }

    void RasterizeLine(const RasterVertex& a, const RasterVertex& b) {
        if (!std::isfinite(a.sx) || !std::isfinite(a.sy) || !std::isfinite(b.sx) || !std::isfinite(b.sy)) return;
        if (!pendingTris.empty()) FlushRasterBatch();
        // Linee/punti restano sul rasterizzatore CPU: prima il readback dell'EFB GPU,
        // poi il batch HW successivo ricarichera' su GPU l'EFB aggiornato (hwCpuDirty).
        if (HwActive() && SyncHwToCpu()) hwCpuDirty = true;
        QueuedState st;
        BuildQueuedState(st);
        int x0 = (int)std::lround(a.sx), y0 = (int)std::lround(a.sy);
        int x1 = (int)std::lround(b.sx), y1 = (int)std::lround(b.sy);
        int steps = std::min(2048, std::max(std::abs(x1 - x0), std::abs(y1 - y0)));
        int32_t ras[4] = {(int32_t)a.c[0], (int32_t)a.c[1], (int32_t)a.c[2], (int32_t)a.c[3]};
        int32_t ras1[4] = {(int32_t)a.c1[0], (int32_t)a.c1[1], (int32_t)a.c1[2], (int32_t)a.c1[3]};
        uint8_t px[4];
        EvaluateTEV(st, ras, ras1, a.u, a.v, px);
        if (steps == 0) {
            if (x0 >= st.scissorX0 && x0 <= st.scissorX1 && y0 >= st.scissorY0 && y0 <= st.scissorY1) {
                WritePixelEFB((uint32_t)x0, (uint32_t)y0, a.sz, st, px);
            }
            return;
        }
        for (int s = 0; s <= steps; ++s) {
            float t = (float)s / (float)steps;
            int x = (int)std::lround(a.sx + (b.sx - a.sx) * t);
            int y = (int)std::lround(a.sy + (b.sy - a.sy) * t);
            if (x >= st.scissorX0 && x <= st.scissorX1 && y >= st.scissorY0 && y <= st.scissorY1) {
                WritePixelEFB((uint32_t)x, (uint32_t)y, a.sz, st, px);
            }
        }
    }

    WII_FORCEINLINE void QueueTriangle(const RasterVertex& v0, const RasterVertex& v1, const RasterVertex& v2) {
        g_Prof.triCount++;
        if (!std::isfinite(v0.sx) || !std::isfinite(v0.sy) ||
            !std::isfinite(v1.sx) || !std::isfinite(v1.sy) ||
            !std::isfinite(v2.sx) || !std::isfinite(v2.sy)) return;
        float area = (v1.sx - v0.sx) * (v2.sy - v0.sy) - (v1.sy - v0.sy) * (v2.sx - v0.sx);
        if (!std::isfinite(area) || std::abs(area) < 1e-4f) return;
        if (cullMode == 3) return;
        if (cullMode == 1 && area < 0.0f) return;
        if (cullMode == 2 && area > 0.0f) return;

        const float loX = std::ceil((std::min)(v0.sx, (std::min)(v1.sx, v2.sx)) - 0.501f);
        const float hiX = std::floor((std::max)(v0.sx, (std::max)(v1.sx, v2.sx)) - 0.499f);
        const float loY = std::ceil((std::min)(v0.sy, (std::min)(v1.sy, v2.sy)) - 0.501f);
        const float hiY = std::floor((std::max)(v0.sy, (std::max)(v1.sy, v2.sy)) - 0.499f);
        const int32_t ss = (int32_t)internalScale;
        const int32_t cMinX = (std::max<int32_t>)(0, scissorX0 * ss);
        const int32_t cMaxX = (std::min<int32_t>)((int32_t)efbW - 1, scissorX1 * ss);
        const int32_t cMinY = (std::max<int32_t>)(0, scissorY0 * ss);
        const int32_t cMaxY = (std::min<int32_t>)((int32_t)efbH - 1, scissorY1 * ss);
        if (hiX < (float)cMinX || loX > (float)cMaxX || hiY < (float)cMinY || loY > (float)cMaxY) return;
        const int32_t minX = (loX > (float)cMinX) ? (int32_t)loX : cMinX;
        const int32_t maxX = (hiX < (float)cMaxX) ? (int32_t)hiX : cMaxX;
        const int32_t minY = (loY > (float)cMinY) ? (int32_t)loY : cMinY;
        const int32_t maxY = (hiY < (float)cMaxY) ? (int32_t)hiY : cMaxY;
        if (minX > maxX || minY > maxY) return;

        if (stateDirty || pendingStates.empty()) {
            const CachedTexture* preTex[16] = {};
            const CachedTexture* preIndTex[4] = {};
            const uint8_t nS = std::min<uint8_t>(activeTevStages, 16);
            const uint8_t nInd = std::min<uint8_t>(numIndStages, 4);
            uint8_t indUsedMask = 0;
            for (uint8_t s = 0; s < nS; ++s) {
                if (tevStages[s].texEnable) preTex[s] = &GetDecodedTexture(tevStages[s].texMap);
                if (nInd > 0 && tevStages[s].indStage < nInd &&
                    (tevStages[s].indMtxSel != 0 || tevStages[s].indAlphaSel != 0)) {
                    indUsedMask |= (uint8_t)(1u << tevStages[s].indStage);
                }
            }
            for (uint8_t b = 0; b < nInd; ++b) {
                if ((indUsedMask & (1u << b)) && (indIMask & (1u << indStages[b].texMap))) {
                    preIndTex[b] = &GetDecodedTexture(indStages[b].texMap);
                }
            }
            pendingStates.emplace_back();
            BuildQueuedState(pendingStates.back(), preTex, preIndTex);
            stateDirty = false;
        }

        QueuedTri t;
        t.v0 = v0; t.v1 = v1; t.v2 = v2;
        t.stateIdx = (uint32_t)(pendingStates.size() - 1);
        t.minX = minX; t.maxX = maxX; t.minY = minY; t.maxY = maxY;
        t.area = area;
        t.invArea = 1.0 / std::abs((double)area);
        t.sign = (area > 0.0f) ? 1.0f : -1.0f;
        const float iwMin = (std::min)(v0.invW, (std::min)(v1.invW, v2.invW));
        const float iwMax = (std::max)(v0.invW, (std::max)(v1.invW, v2.invW));
        const bool sameNonZeroSign = (iwMin > 0.0f) || (iwMax < 0.0f);
        const float minAbsIW = (iwMin > 0.0f) ? iwMin : -iwMax;
        t.affine = sameNonZeroSign && ((iwMax - iwMin) <= (std::max)(1e-6f, 0.002f * minAbsIW));
        t.flatZ = (v0.sz == v1.sz && v1.sz == v2.sz);
        if (t.flatZ) t.flatZ24 = FloatZToZ24(v0.sz);
        t.flatColor = (std::memcmp(v0.c, v1.c, 4) == 0 && std::memcmp(v1.c, v2.c, 4) == 0);
        if (!t.affine) ++batchPerspTris;
        if (pendingStates[t.stateIdx].activeTevStages > 1) ++batchSlowTevTris;
        pendingTris.push_back(t);
        uint64_t triBbox = (uint64_t)(maxX - minX + 1) * (uint64_t)(maxY - minY + 1);
        totalBboxPx += triBbox;
        const auto& qs = pendingStates[t.stateIdx];
        const uint32_t peBkt = (qs.peFastKind == PE_GENERIC) ? 3u : (qs.peFastKind >= 16u) ? 1u : std::min<uint32_t>(qs.peFastKind >> 2, 2u);
        ++g_Prof.peTriCnt[peBkt];
        g_Prof.peBboxPx[peBkt] += triBbox;
        if (qs.tevFastMode == TEV_GENERIC) { ++g_Prof.tevGenTri; g_Prof.tevGenBbox += triBbox; }
        if (minY < batchMinY) batchMinY = minY;
        if (maxY > batchMaxY) batchMaxY = maxY;
    }

    template <int ZMode, bool Blend45, bool HasAT, typename EvalFn, typename StepFn>
    WII_FORCEINLINE void RunScanlinePETpl(int32_t sx0, int32_t sx1, size_t idx, double z, double dz,
                                          bool flatZ, uint32_t flatZ24, const QueuedState& st,
                                          EvalFn&& evalTev, StepFn&& stepAll) {
        auto EmitOut = [&](size_t i, uint32_t z24, const uint8_t px[4]) {
            if constexpr (HasAT) { if (px[3] <= st.alphaGtThresh) return; }
            if constexpr (ZMode == 1 || ZMode == 2) efbDepth24[i] = z24;
            if constexpr (Blend45) BlendSrcAlphaInvSrcAlpha(efbColor[i], px, true);
            else efbColor[i] = PackRGBA(px);
            FinishEfbWrite(i, st);
        };
        if constexpr (ZMode == 0) {
            for (int32_t x = sx0; x <= sx1; ++x, ++idx) {
                uint8_t px[4]; evalTev(px);
                EmitOut(idx, 0u, px);
                stepAll();
            }
        } else if constexpr (ZMode == 1) {
            if (flatZ) {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx) { uint8_t px[4]; evalTev(px); EmitOut(idx, flatZ24, px); stepAll(); }
            } else {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) { uint8_t px[4]; evalTev(px); EmitOut(idx, FloatZToZ24(z), px); stepAll(); }
            }
        } else {
            if (flatZ) {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx) {
                    if (flatZ24 <= efbDepth24[idx]) { uint8_t px[4]; evalTev(px); EmitOut(idx, flatZ24, px); }
                    stepAll();
                }
            } else {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) {
                    const uint32_t z24 = FloatZToZ24(z);
                    if (z24 <= efbDepth24[idx]) { uint8_t px[4]; evalTev(px); EmitOut(idx, z24, px); }
                    stepAll();
                }
            }
        }
    }

    template <bool HasAT, typename EvalFn, typename StepFn>
    WII_FORCEINLINE void RunScanlinePEAlphaOnly(int32_t sx0, int32_t sx1, size_t idx, double z, double dz,
                                                bool flatZ, uint32_t flatZ24, const QueuedState& st,
                                                EvalFn&& evalTev, StepFn&& stepAll) {
        auto EmitAlphaZ = [&](size_t i, uint32_t z24, const uint8_t px[4]) {
            if constexpr (HasAT) { if (px[3] <= st.alphaGtThresh) return; }
            efbDepth24[i] = z24;
            if (st.efbPixelFormat == 1 || st.efbPixelFormat > 2) {
                efbColor[i] = (efbColor[i] & 0x00FFFFFFu) | ((uint32_t)px[3] << 24);
                FinishEfbWrite(i, st);
            }
        };
        if (flatZ) {
            for (int32_t x = sx0; x <= sx1; ++x, ++idx) { uint8_t px[4]; evalTev(px); EmitAlphaZ(idx, flatZ24, px); stepAll(); }
        } else {
            for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) { uint8_t px[4]; evalTev(px); EmitAlphaZ(idx, FloatZToZ24(z), px); stepAll(); }
        }
    }

    template <typename EvalFn, typename StepFn>
    WII_FORCEINLINE void RunScanlinePE(int32_t sx0, int32_t sx1, size_t idx, double z, double dz,
                                       bool flatZ, uint32_t flatZ24, const QueuedState& st,
                                       EvalFn&& evalTev, StepFn&& stepAll) {
        switch (st.peFastKind) {
            case 0:  RunScanlinePETpl<0, false, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 1:  RunScanlinePETpl<0, false, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 2:  RunScanlinePETpl<0, true,  false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 3:  RunScanlinePETpl<0, true,  true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 4:  RunScanlinePETpl<1, false, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 5:  RunScanlinePETpl<1, false, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 6:  RunScanlinePETpl<1, true,  false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 7:  RunScanlinePETpl<1, true,  true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 8:  RunScanlinePETpl<2, false, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 9:  RunScanlinePETpl<2, false, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 10: RunScanlinePETpl<2, true,  false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 11: RunScanlinePETpl<2, true,  true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 12: RunScanlinePETpl<3, false, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 13: RunScanlinePETpl<3, false, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 14: RunScanlinePETpl<3, true,  false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 15: RunScanlinePETpl<3, true,  true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 16: RunScanlinePEAlphaOnly<false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            case 17: RunScanlinePEAlphaOnly<true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, evalTev, stepAll); return;
            default: break;
        }
        const bool needZ = st.zEnable || FogActive(st);
        for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) {
            const uint32_t z24 = needZ ? (flatZ ? flatZ24 : FloatZToZ24(z)) : 0u;
            if (st.zEnable && !ZPass24(z24, efbDepth24[idx], st.zFunc)) { stepAll(); continue; }
            uint8_t px[4]; evalTev(px);
            if (st.alphaAlways || AlphaPass(px[3], st)) { if (st.zEnable && st.zUpdate) efbDepth24[idx] = z24; WriteColorEFB(idx, st, px, z24); }
            stepAll();
        }
    }

    template <int ZMode, bool Blend45, typename SampleTexFn, typename StepFn>
    WII_FORCEINLINE void RunTexReplaceTpl(int32_t sx0, int32_t sx1, size_t idx, double z, double dz,
                                          bool flatZ, uint32_t flatZ24, const QueuedState& st,
                                          SampleTexFn&& sampleTex0, StepFn&& stepAll) {
        auto StorePx = [&](size_t i, uint32_t c) {
            if constexpr (Blend45) {
                const uint8_t s[4] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16), (uint8_t)(c >> 24)};
                BlendSrcAlphaInvSrcAlpha(efbColor[i], s, true);
            } else {
                efbColor[i] = c;
            }
            FinishEfbWrite(i, st);
        };
        if constexpr (ZMode == 0) {
            for (int32_t x = sx0; x <= sx1; ++x, ++idx) { StorePx(idx, sampleTex0()); stepAll(); }
        } else if constexpr (ZMode == 1) {
            if (flatZ) {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx) { efbDepth24[idx] = flatZ24; StorePx(idx, sampleTex0()); stepAll(); }
            } else {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) { efbDepth24[idx] = FloatZToZ24(z); StorePx(idx, sampleTex0()); stepAll(); }
            }
        } else if constexpr (ZMode == 2) {
            if (flatZ) {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx) {
                    if (flatZ24 <= efbDepth24[idx]) { efbDepth24[idx] = flatZ24; StorePx(idx, sampleTex0()); }
                    stepAll();
                }
            } else {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) {
                    const uint32_t z24 = FloatZToZ24(z);
                    if (z24 <= efbDepth24[idx]) { efbDepth24[idx] = z24; StorePx(idx, sampleTex0()); }
                    stepAll();
                }
            }
        } else {
            if (flatZ) {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx) {
                    if (flatZ24 <= efbDepth24[idx]) StorePx(idx, sampleTex0());
                    stepAll();
                }
            } else {
                for (int32_t x = sx0; x <= sx1; ++x, ++idx, z += dz) {
                    const uint32_t z24 = FloatZToZ24(z);
                    if (z24 <= efbDepth24[idx]) StorePx(idx, sampleTex0());
                    stepAll();
                }
            }
        }
    }

    template <typename SampleTexFn, typename StepFn>
    WII_FORCEINLINE void RunTexReplacePE(int32_t sx0, int32_t sx1, size_t idx, double z, double dz,
                                         bool flatZ, uint32_t flatZ24, const QueuedState& st,
                                         SampleTexFn&& sampleTex0, StepFn&& stepAll) {
        switch (st.peFastKind) {
            case 0:  RunTexReplaceTpl<0, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            case 2:  RunTexReplaceTpl<0, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            case 4:  RunTexReplaceTpl<1, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            case 6:  RunTexReplaceTpl<1, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            case 8:  RunTexReplaceTpl<2, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            case 10: RunTexReplaceTpl<2, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            case 12: RunTexReplaceTpl<3, false>(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
            default: RunTexReplaceTpl<3, true >(sx0, sx1, idx, z, dz, flatZ, flatZ24, st, sampleTex0, stepAll); return;
        }
    }

    void RasterizeTriSlice(const QueuedTri& tri, const QueuedState& st, int32_t y0Band, int32_t y1Band, uint64_t& localPx) {
        const int32_t yStart = std::max(tri.minY, y0Band), yEnd = std::min(tri.maxY, y1Band - 1);
        if (yStart > yEnd) return;
        const RasterVertex &v0 = tri.v0, &v1 = tri.v1, &v2 = tri.v2;
        const double sign = (double)tri.sign;
        const double dx0 = (double)v2.sx - (double)v1.sx, dy0 = (double)v2.sy - (double)v1.sy;
        const double dx1 = (double)v0.sx - (double)v2.sx, dy1 = (double)v0.sy - (double)v2.sy;
        const double dx2 = (double)v1.sx - (double)v0.sx, dy2 = (double)v1.sy - (double)v0.sy;
        const double A0 = -dy0 * sign, A1 = -dy1 * sign, A2 = -dy2 * sign;
        const double db0D = A0 * tri.invArea, db1D = A1 * tri.invArea;
        const double db0DyD = dx0 * sign * tri.invArea, db1DyD = dx1 * sign * tri.invArea;
        const float dw0 = (float)A0, dw1 = (float)A1, invAreaF = (float)tri.invArea, db0 = (float)db0D, db1 = (float)db1D;
        const double dz = (st.zEnable && !tri.flatZ) ? (db0D * ((double)v0.sz - (double)v2.sz) + db1D * ((double)v1.sz - (double)v2.sz)) : 0.0;
        const float r0 = (float)v0.c[0], r1 = (float)v1.c[0], r2 = (float)v2.c[0];
        const float g0 = (float)v0.c[1], g1 = (float)v1.c[1], g2 = (float)v2.c[1];
        const float b0c = (float)v0.c[2], b1c = (float)v1.c[2], b2c = (float)v2.c[2];
        const float a0 = (float)v0.c[3], a1 = (float)v1.c[3], a2 = (float)v2.c[3];
        const int32_t flatRas[4] = {(int32_t)v0.c[0], (int32_t)v0.c[1], (int32_t)v0.c[2], (int32_t)v0.c[3]};
        const int32_t flatRas1[4] = {(int32_t)v0.c1[0], (int32_t)v0.c1[1], (int32_t)v0.c1[2], (int32_t)v0.c1[3]};
        const bool smoothRas = st.needRas && !tri.flatColor;

        const bool mipPath = st.anyMip && st.textureFilterEnabled;
        const bool singleTcPath = !mipPath && (st.singleTexPtr != nullptr) && ((st.usedTcMask & (st.usedTcMask - 1)) == 0);
        const uint8_t singleTc = st.singleTexCoord;
        const CachedTexture* singleTex = singleTcPath ? st.singleTexPtr : nullptr;
        const int32_t texW = singleTex ? (int32_t)singleTex->width : 0, texH = singleTex ? (int32_t)singleTex->height : 0;
        const uint32_t wrapS = st.singleTexWrapS, wrapT = st.singleTexWrapT;
        const uint32_t* texRgba = singleTex ? singleTex->rgba.data() : nullptr;
        const bool replaceTexDirect = (st.tevFastMode == TEV_REPLACE_TEX) &&
                                      (st.peFastKind < 16u) && ((st.peFastKind & 1u) == 0u);

        const int64_t affFpDr = (tri.affine && smoothRas) ? FastRoundI64((double)(db0 * (r0 - r2) + db1 * (r1 - r2)) * 65536.0) : 0;
        const int64_t affFpDg = (tri.affine && smoothRas) ? FastRoundI64((double)(db0 * (g0 - g2) + db1 * (g1 - g2)) * 65536.0) : 0;
        const int64_t affFpDb = (tri.affine && smoothRas) ? FastRoundI64((double)(db0 * (b0c - b2c) + db1 * (b1c - b2c)) * 65536.0) : 0;
        const int64_t affFpDa = (tri.affine && smoothRas) ? FastRoundI64((double)(db0 * (a0 - a2) + db1 * (a1 - a2)) * 65536.0) : 0;

        float affDu0 = 0.0f, affDv0 = 0.0f, affDu[8] = {}, affDv[8] = {};
        float affDuDx[8] = {}, affDuDy[8] = {}, affDvDx[8] = {}, affDvDy[8] = {};
        bool canAffFixedTex = false, canAffMultiFp = false;
        int64_t affFpDu = 0, affFpDv = 0, affStFpDu[16] = {}, affStFpDv[16] = {};
        if (tri.affine && st.hasAnyTex) {
            if (mipPath) {
                for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                    const double u0c = (double)v0.u[t] - (double)v2.u[t];
                    const double u1c = (double)v1.u[t] - (double)v2.u[t];
                    const double v0c = (double)v0.v[t] - (double)v2.v[t];
                    const double v1c = (double)v1.v[t] - (double)v2.v[t];
                    affDuDx[t] = (float)(db0D * u0c + db1D * u1c);
                    affDuDy[t] = (float)(db0DyD * u0c + db1DyD * u1c);
                    affDvDx[t] = (float)(db0D * v0c + db1D * v1c);
                    affDvDy[t] = (float)(db0DyD * v0c + db1DyD * v1c);
                }
            }
            if (singleTex) {
                affDu0 = db0 * (v0.u[singleTc] - v2.u[singleTc]) + db1 * (v1.u[singleTc] - v2.u[singleTc]);
                affDv0 = db0 * (v0.v[singleTc] - v2.v[singleTc]) + db1 * (v1.v[singleTc] - v2.v[singleTc]);
                canAffFixedTex = (texW <= 2048 && texH <= 2048 && std::isfinite(affDu0) && std::isfinite(affDv0) && std::abs(affDu0) < 512.0f && std::abs(affDv0) < 512.0f);
                if (canAffFixedTex) {
                    affFpDu = FastRoundI64((double)affDu0 * (double)texW * 65536.0);
                    affFpDv = FastRoundI64((double)affDv0 * (double)texH * 65536.0);
                }
            } else {
                for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                    affDu[t] = db0 * (v0.u[t] - v2.u[t]) + db1 * (v1.u[t] - v2.u[t]);
                    affDv[t] = db0 * (v0.v[t] - v2.v[t]) + db1 * (v1.v[t] - v2.v[t]);
                }
                canAffMultiFp = !st.hasIndirect && (st.texStageCount > 0);
                for (uint8_t k = 0; k < st.texStageCount; ++k) {
                    const uint8_t s = st.texStageIdx[k], tc = st.tevStages[s].texCoord & 7;
                    const CachedTexture* tex = st.stageTex[s];
                    if (tex->width > 2048 || tex->height > 2048 || !std::isfinite(affDu[tc]) || !std::isfinite(affDv[tc]) || std::abs(affDu[tc]) >= 512.0f || std::abs(affDv[tc]) >= 512.0f) {
                        canAffMultiFp = false; break;
                    }
                    affStFpDu[s] = FastRoundI64((double)affDu[tc] * (double)tex->width * 65536.0);
                    affStFpDv[s] = FastRoundI64((double)affDv[tc] * (double)tex->height * 65536.0);
                }
            }
        }

        float mipDqDx = 0.0f, mipDqDy = 0.0f;
        float mipDuqDx[8] = {}, mipDuqDy[8] = {}, mipDvqDx[8] = {}, mipDvqDy[8] = {};
        if (mipPath && !tri.affine) {
            const double iw0c = (double)v0.invW - (double)v2.invW;
            const double iw1c = (double)v1.invW - (double)v2.invW;
            mipDqDx = (float)(db0D * iw0c + db1D * iw1c);
            mipDqDy = (float)(db0DyD * iw0c + db1DyD * iw1c);
            for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                const double u0q = (double)v0.u[t] * (double)v0.invW - (double)v2.u[t] * (double)v2.invW;
                const double u1q = (double)v1.u[t] * (double)v1.invW - (double)v2.u[t] * (double)v2.invW;
                const double v0q = (double)v0.v[t] * (double)v0.invW - (double)v2.v[t] * (double)v2.invW;
                const double v1q = (double)v1.v[t] * (double)v1.invW - (double)v2.v[t] * (double)v2.invW;
                mipDuqDx[t] = (float)(db0D * u0q + db1D * u1q);
                mipDuqDy[t] = (float)(db0DyD * u0q + db1DyD * u1q);
                mipDvqDx[t] = (float)(db0D * v0q + db1D * v1q);
                mipDvqDy[t] = (float)(db0DyD * v0q + db1DyD * v1q);
            }
        }
        const float minTriIW = (std::min)(v0.invW, (std::min)(v1.invW, v2.invW));
        const bool perspSpanOk = !mipPath && !tri.affine && !st.needRas1 && (st.hasAnyTex || st.hasIndirect || smoothRas) && (minTriIW > 1e-6f);
        float dq = 0.0f, duq[8] = {}, dvq[8] = {}, drq = 0.0f, dgq = 0.0f, dbq = 0.0f, daq = 0.0f;
        if (perspSpanOk) {
            dq = db0 * (v0.invW - v2.invW) + db1 * (v1.invW - v2.invW);
            for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                duq[t] = db0 * (v0.u[t] * v0.invW - v2.u[t] * v2.invW) + db1 * (v1.u[t] * v1.invW - v2.u[t] * v2.invW);
                dvq[t] = db0 * (v0.v[t] * v0.invW - v2.v[t] * v2.invW) + db1 * (v1.v[t] * v1.invW - v2.v[t] * v2.invW);
            }
            if (smoothRas) {
                drq = db0 * (r0 * v0.invW - r2 * v2.invW) + db1 * (r1 * v1.invW - r2 * v2.invW);
                dgq = db0 * (g0 * v0.invW - g2 * v2.invW) + db1 * (g1 * v1.invW - g2 * v2.invW);
                dbq = db0 * (b0c * v0.invW - b2c * v2.invW) + db1 * (b1c * v1.invW - b2c * v2.invW);
                daq = db0 * (a0 * v0.invW - a2 * v2.invW) + db1 * (a1 * v1.invW - a2 * v2.invW);
            }
        }

        auto EmitLinearSpan = [&](int32_t sx, int32_t ex, size_t idx, double z,
                                  float u0, float v0c, float du0, float dv0,
                                  bool preFp1, int64_t preFpDu, int64_t preFpDv,
                                  const float curU[8], const float curV[8],
                                  const float duA[8], const float dvA[8],
                                  bool preMultiFp, const int64_t preStFpDu[16], const int64_t preStFpDv[16],
                                  int64_t fpR, int64_t fpG, int64_t fpB, int64_t fpA,
                                  int64_t fpDr, int64_t fpDg, int64_t fpDb, int64_t fpDa) {
            int32_t dynRas[4];
            auto GetRas = [&]() -> const int32_t* {
                if (!smoothRas) return flatRas;
                dynRas[0] = std::clamp((int32_t)(fpR >> 16), 0, 255);
                dynRas[1] = std::clamp((int32_t)(fpG >> 16), 0, 255);
                dynRas[2] = std::clamp((int32_t)(fpB >> 16), 0, 255);
                dynRas[3] = std::clamp((int32_t)(fpA >> 16), 0, 255);
                return dynRas;
            };
            auto StepRas = [&]() { if (smoothRas) { fpR += fpDr; fpG += fpDg; fpB += fpDb; fpA += fpDa; } };
            auto EmitTex1 = [&](auto&& sample0, auto&& step0) {
                if (replaceTexDirect) RunTexReplacePE(sx, ex, idx, z, dz, tri.flatZ, tri.flatZ24, st, sample0, step0);
                else RunScanlinePE(sx, ex, idx, z, dz, tri.flatZ, tri.flatZ24, st, [&](uint8_t px[4]) {
                    const uint32_t tpx = sample0();
                    EvaluateTEVImpl(st, GetRas(), flatRas1, [tpx](uint8_t) -> uint32_t { return tpx; }, px);
                }, step0);
            };

            if (!st.hasAnyTex && !st.hasIndirect) {
                RunScanlinePE(sx, ex, idx, z, dz, tri.flatZ, tri.flatZ24, st,
                              [&](uint8_t px[4]) { EvaluateTEVImpl(st, GetRas(), flatRas1, [](uint8_t) -> uint32_t { return 0xFFFFFFFFu; }, px); }, StepRas);
                return;
            }
            if (singleTex && st.singleTexBilinear) {
                // GX asked for linear filtering: 4-tap fetch from the same 16.16 texel stepping.
                int64_t curU = FastRoundI64((double)u0 * (double)texW * 65536.0);
                int64_t curV = FastRoundI64((double)v0c * (double)texH * 65536.0);
                const int64_t bilDu = FastRoundI64((double)du0 * (double)texW * 65536.0);
                const int64_t bilDv = FastRoundI64((double)dv0 * (double)texH * 65536.0);
                EmitTex1([&]() { return SampleBilinearFp(texRgba, texW, texH, wrapS, wrapT, curU, curV); },
                         [&]() { curU += bilDu; curV += bilDv; StepRas(); });
                return;
            }
            if (singleTex) {
                bool hasFixed = preFp1;
                int64_t sFpDu = preFpDu, sFpDv = preFpDv;
                if (!hasFixed && !tri.affine && texW <= 2048 && texH <= 2048 &&
                    std::isfinite(du0) && std::isfinite(dv0) && std::abs(du0) < 512.0f && std::abs(dv0) < 512.0f) {
                    hasFixed = true;
                    sFpDu = FastRoundI64((double)du0 * (double)texW * 65536.0);
                    sFpDv = FastRoundI64((double)dv0 * (double)texH * 65536.0);
                }
                if (hasFixed && std::isfinite(u0) && std::isfinite(v0c) && std::abs(u0) < 512.0f && std::abs(v0c) < 512.0f) {
                    int64_t fpU = FastFloor64((double)u0 * (double)texW * 65536.0);
                    int64_t fpV = FastFloor64((double)v0c * (double)texH * 65536.0);
                    const bool pow2S = (texW > 0) && ((texW & (texW - 1)) == 0);
                    const bool pow2T = (texH > 0) && ((texH & (texH - 1)) == 0);
                    if (sFpDv == 0) {
                        const int32_t ty = WrapCoordFast((int32_t)(fpV >> 16), texH, wrapT);
                        const uint32_t* texRow = texRgba + (size_t)ty * (size_t)texW;
                        const int32_t tx0 = (int32_t)(fpU >> 16), tx1 = (int32_t)((fpU + (int64_t)(ex - sx) * sFpDu) >> 16);
                        auto StepU = [&]() { fpU += sFpDu; StepRas(); };
                        if (wrapS == 0 && texW > 0 && (uint32_t)tx0 < (uint32_t)texW && (uint32_t)tx1 < (uint32_t)texW)
                            EmitTex1([&]() { return texRow[(size_t)(fpU >> 16)]; }, StepU);
                        else if (wrapS == 1 && pow2S) {
                            const int32_t maskS = texW - 1;
                            EmitTex1([&]() { return texRow[(size_t)((fpU >> 16) & maskS)]; }, StepU);
                        } else
                            EmitTex1([&]() { return texRow[(size_t)WrapCoordFast((int32_t)(fpU >> 16), texW, wrapS)]; }, StepU);
                    } else {
                        auto StepUV = [&]() { fpU += sFpDu; fpV += sFpDv; StepRas(); };
                        const int32_t tx0 = (int32_t)(fpU >> 16), tx1 = (int32_t)((fpU + (int64_t)(ex - sx) * sFpDu) >> 16);
                        const int32_t ty0 = (int32_t)(fpV >> 16), ty1 = (int32_t)((fpV + (int64_t)(ex - sx) * sFpDv) >> 16);
                        if (wrapS == 0 && wrapT == 0 && texW > 0 && texH > 0 &&
                            (uint32_t)tx0 < (uint32_t)texW && (uint32_t)tx1 < (uint32_t)texW &&
                            (uint32_t)ty0 < (uint32_t)texH && (uint32_t)ty1 < (uint32_t)texH) {
                            EmitTex1([&]() { return texRgba[(size_t)(fpV >> 16) * (size_t)texW + (size_t)(fpU >> 16)]; }, StepUV);
                        } else if (wrapS == 1 && wrapT == 1 && pow2S && pow2T) {
                            const int32_t maskS = texW - 1, maskT = texH - 1;
                            EmitTex1([&]() { return texRgba[(size_t)((fpV >> 16) & maskT) * (size_t)texW + (size_t)((fpU >> 16) & maskS)]; }, StepUV);
                        } else {
                            EmitTex1([&]() {
                                const int32_t tx = WrapCoordFast((int32_t)(fpU >> 16), texW, wrapS), ty = WrapCoordFast((int32_t)(fpV >> 16), texH, wrapT);
                                return texRgba[(size_t)ty * (size_t)texW + (size_t)tx];
                            }, StepUV);
                        }
                    }
                } else {
                    EmitTex1([&]() { return SampleCachedTextureFast(*singleTex, wrapS, wrapT, u0, v0c); },
                             [&]() { u0 += du0; v0c += dv0; StepRas(); });
                }
                return;
            }

            float locU[8], locV[8];
            for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) { locU[t] = curU[t]; locV[t] = curV[t]; }
            bool rowFp = !st.hasIndirect && (preMultiFp || (!tri.affine && st.texStageCount > 0));
            int64_t fpU[16], fpV[16], mFpDu[16], mFpDv[16];
            if (rowFp) {
                for (uint8_t k = 0; k < st.texStageCount; ++k) {
                    const uint8_t s = st.texStageIdx[k], tc = st.tevStages[s].texCoord & 7;
                    const CachedTexture* tex = st.stageTex[s];
                    if (!std::isfinite(locU[tc]) || !std::isfinite(locV[tc]) || std::abs(locU[tc]) >= 512.0f || std::abs(locV[tc]) >= 512.0f ||
                        (!preMultiFp && (tex->width > 2048 || tex->height > 2048 || !std::isfinite(duA[tc]) || !std::isfinite(dvA[tc]) || std::abs(duA[tc]) >= 512.0f || std::abs(dvA[tc]) >= 512.0f))) {
                        rowFp = false; break;
                    }
                    fpU[s] = FastFloor64((double)locU[tc] * (double)tex->width * 65536.0);
                    fpV[s] = FastFloor64((double)locV[tc] * (double)tex->height * 65536.0);
                    if (preMultiFp) { mFpDu[s] = preStFpDu[s]; mFpDv[s] = preStFpDv[s]; }
                    else { mFpDu[s] = FastRoundI64((double)duA[tc] * (double)tex->width * 65536.0); mFpDv[s] = FastRoundI64((double)dvA[tc] * (double)tex->height * 65536.0); }
                }
            }
            if (rowFp) {
                RunScanlinePE(sx, ex, idx, z, dz, tri.flatZ, tri.flatZ24, st, [&](uint8_t px[4]) {
                    EvaluateTEVImpl(st, GetRas(), flatRas1, [&](uint8_t s) -> uint32_t {
                        const CachedTexture* tex = st.stageTex[s]; const auto& txs = st.textures[st.tevStages[s].texMap & 7];
                        return tex->rgba[(size_t)WrapCoordFast((int32_t)(fpV[s] >> 16), (int32_t)tex->height, txs.wrapT) * tex->width +
                                         (size_t)WrapCoordFast((int32_t)(fpU[s] >> 16), (int32_t)tex->width, txs.wrapS)];
                    }, px);
                }, [&]() { for (uint8_t k = 0; k < st.texStageCount; ++k) { const uint8_t s = st.texStageIdx[k]; fpU[s] += mFpDu[s]; fpV[s] += mFpDv[s]; } StepRas(); });
            } else {
                RunScanlinePE(sx, ex, idx, z, dz, tri.flatZ, tri.flatZ24, st, [&](uint8_t px[4]) { EvaluateTEV(st, GetRas(), flatRas1, locU, locV, px); },
                              [&]() { for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) { locU[t] += duA[t]; locV[t] += dvA[t]; } StepRas(); });
            }
        };

        static constexpr float kInvSpan[17] = {
            0.0f, 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 0.2f, 1.0f / 6.0f, 1.0f / 7.0f, 0.125f,
            1.0f / 9.0f, 0.1f, 1.0f / 11.0f, 1.0f / 12.0f, 1.0f / 13.0f, 1.0f / 14.0f, 1.0f / 15.0f, 0.0625f
        };
        static const float kZeroUV[8] = {};

        for (int32_t y = yStart; y <= yEnd; ++y) {
            const float py = (float)y + 0.5f;
            const double C0 = (dx0 * ((double)py - (double)v1.sy) - dy0 * (0.5 - (double)v1.sx)) * sign;
            const double C1 = (dx1 * ((double)py - (double)v2.sy) - dy1 * (0.5 - (double)v2.sx)) * sign;
            const double C2 = (dx2 * ((double)py - (double)v0.sy) - dy2 * (0.5 - (double)v0.sx)) * sign;
            int32_t sx0 = tri.minX, sx1 = tri.maxX;
            auto ClipEdge = [&](double A, double C) -> bool {
                if (A > 0.0) { int64_t xm = FastCeil64(-C / A); if (xm > sx1) return false; if (xm > sx0) sx0 = (int32_t)xm; }
                else if (A < 0.0) { int64_t xM = FastFloor64(-C / A); if (xM < sx0) return false; if (xM < sx1) sx1 = (int32_t)xM; }
                else if (C < 0.0) return false;
                return sx0 <= sx1;
            };
            if (!ClipEdge(A0, C0) || !ClipEdge(A1, C1) || !ClipEdge(A2, C2)) continue;

            localPx += (uint64_t)(sx1 - sx0 + 1);
            const size_t idx0 = (size_t)y * efbW + (uint32_t)sx0;
            const double w0D = A0 * (double)sx0 + C0, w1D = A1 * (double)sx0 + C1;
            const double b0D = std::max(0.0, w0D * tri.invArea), b1D = std::max(0.0, w1D * tri.invArea), b2D = std::max(0.0, 1.0 - b0D - b1D);
            const float b0_0 = (float)b0D, b1_0 = (float)b1D, b2_0 = (float)b2D;
            const double zStart = (!st.zEnable || tri.flatZ) ? 0.0 : ((double)v2.sz + b0D * ((double)v0.sz - (double)v2.sz) + b1D * ((double)v1.sz - (double)v2.sz));

            if (tri.affine && !st.needRas1 && !mipPath) {
                const int64_t fpR = smoothRas ? FastFloor64((double)(b0_0 * r0 + b1_0 * r1 + b2_0 * r2) * 65536.0) : 0;
                const int64_t fpG = smoothRas ? FastFloor64((double)(b0_0 * g0 + b1_0 * g1 + b2_0 * g2) * 65536.0) : 0;
                const int64_t fpB = smoothRas ? FastFloor64((double)(b0_0 * b0c + b1_0 * b1c + b2_0 * b2c) * 65536.0) : 0;
                const int64_t fpA = smoothRas ? FastFloor64((double)(b0_0 * a0 + b1_0 * a1 + b2_0 * a2) * 65536.0) : 0;
                float u0 = 0.0f, v0c = 0.0f, curU[8] = {}, curV[8] = {};
                if (singleTex) {
                    u0 = b0_0 * v0.u[singleTc] + b1_0 * v1.u[singleTc] + b2_0 * v2.u[singleTc];
                    v0c = b0_0 * v0.v[singleTc] + b1_0 * v1.v[singleTc] + b2_0 * v2.v[singleTc];
                } else if (st.hasAnyTex) {
                    for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                        curU[t] = b0_0 * v0.u[t] + b1_0 * v1.u[t] + b2_0 * v2.u[t];
                        curV[t] = b0_0 * v0.v[t] + b1_0 * v1.v[t] + b2_0 * v2.v[t];
                    }
                }
                EmitLinearSpan(sx0, sx1, idx0, zStart, u0, v0c, affDu0, affDv0, canAffFixedTex, affFpDu, affFpDv,
                               curU, curV, affDu, affDv, canAffMultiFp, affStFpDu, affStFpDv,
                               fpR, fpG, fpB, fpA, affFpDr, affFpDg, affFpDb, affFpDa);
            } else if (!st.hasAnyTex && !st.hasIndirect && !smoothRas && !st.needRas1) {
                RunScanlinePE(sx0, sx1, idx0, zStart, dz, tri.flatZ, tri.flatZ24, st,
                              [&](uint8_t px[4]) { EvaluateTEVImpl(st, flatRas, flatRas1, [](uint8_t) -> uint32_t { return 0xFFFFFFFFu; }, px); }, []() {});
            } else if (perspSpanOk) {
                float q = b0_0 * v0.invW + b1_0 * v1.invW + b2_0 * v2.invW;
                float w = 1.0f / q;
                float rq = 0.0f, gq = 0.0f, bq = 0.0f, aq = 0.0f, rCur = 0.0f, gCur = 0.0f, bCur = 0.0f, aCur = 0.0f;
                int64_t fpR = 0, fpG = 0, fpB = 0, fpA = 0;
                if (smoothRas) {
                    rq = b0_0 * (r0 * v0.invW) + b1_0 * (r1 * v1.invW) + b2_0 * (r2 * v2.invW);
                    gq = b0_0 * (g0 * v0.invW) + b1_0 * (g1 * v1.invW) + b2_0 * (g2 * v2.invW);
                    bq = b0_0 * (b0c * v0.invW) + b1_0 * (b1c * v1.invW) + b2_0 * (b2c * v2.invW);
                    aq = b0_0 * (a0 * v0.invW) + b1_0 * (a1 * v1.invW) + b2_0 * (a2 * v2.invW);
                    rCur = rq * w; gCur = gq * w; bCur = bq * w; aCur = aq * w;
                    fpR = FastFloor64((double)rCur * 65536.0); fpG = FastFloor64((double)gCur * 65536.0);
                    fpB = FastFloor64((double)bCur * 65536.0); fpA = FastFloor64((double)aCur * 65536.0);
                }
                auto Fits = [&](int32_t d, float tol) -> bool {
                    const float qTest = q + (float)d * dq;
                    return (qTest > 1e-6f) && (std::abs(qTest - q) <= tol * (std::min)(q, qTest));
                };
                auto PickSpan = [&](int32_t rem, int32_t& spanLen, int32_t& dxEnd) {
                    spanLen = 4; dxEnd = 4;
                    if (rem > 16) {
                        if (Fits(16, 0.08f)) { spanLen = 16; dxEnd = 16; }
                        else if (Fits(8, 0.16f)) { spanLen = 8; dxEnd = 8; }
                    } else if (Fits(rem - 1, 0.08f) || (rem <= 8 && Fits(rem - 1, 0.16f)) || rem <= 4) {
                        spanLen = rem; dxEnd = rem - 1;
                    } else if (rem > 8 && Fits(8, 0.16f)) {
                        spanLen = 8; dxEnd = 8;
                    }
                };
                int32_t px = sx0;
                size_t idxCur = idx0;
                double zCur = zStart;
                if (singleTex) {
                    float uqS = b0_0 * (v0.u[singleTc] * v0.invW) + b1_0 * (v1.u[singleTc] * v1.invW) + b2_0 * (v2.u[singleTc] * v2.invW);
                    float vqS = b0_0 * (v0.v[singleTc] * v0.invW) + b1_0 * (v1.v[singleTc] * v1.invW) + b2_0 * (v2.v[singleTc] * v2.invW);
                    float uCurS = uqS * w, vCurS = vqS * w;
                    const float duqS = duq[singleTc], dvqS = dvq[singleTc];
                    while (px <= sx1) {
                        const int32_t rem = sx1 - px + 1;
                        if (rem == 1) {
                            EmitLinearSpan(px, px, idxCur, zCur, uCurS, vCurS, 0.0f, 0.0f, false, 0, 0,
                                           kZeroUV, kZeroUV, kZeroUV, kZeroUV, false, nullptr, nullptr,
                                           fpR, fpG, fpB, fpA, 0, 0, 0, 0);
                            break;
                        }
                        int32_t spanLen, dxEnd;
                        PickSpan(rem, spanLen, dxEnd);
                        const float dF = (float)dxEnd, invDx = kInvSpan[dxEnd];
                        const float qEnd = (std::max)(1e-6f, q + dF * dq), wEnd = 1.0f / qEnd;
                        const float uqEndS = uqS + dF * duqS, vqEndS = vqS + dF * dvqS;
                        const float uEndS = uqEndS * wEnd, vEndS = vqEndS * wEnd;
                        const float spDuS = (uEndS - uCurS) * invDx, spDvS = (vEndS - vCurS) * invDx;
                        float rEnd = 0.0f, gEnd = 0.0f, bEnd = 0.0f, aEnd = 0.0f, rqEnd = 0.0f, gqEnd = 0.0f, bqEnd = 0.0f, aqEnd = 0.0f;
                        int64_t fpDr = 0, fpDg = 0, fpDb = 0, fpDa = 0;
                        if (smoothRas) {
                            rqEnd = rq + dF * drq; gqEnd = gq + dF * dgq; bqEnd = bq + dF * dbq; aqEnd = aq + dF * daq;
                            rEnd = rqEnd * wEnd; gEnd = gqEnd * wEnd; bEnd = bqEnd * wEnd; aEnd = aqEnd * wEnd;
                            fpDr = FastRoundI64((double)(rEnd - rCur) * (double)invDx * 65536.0);
                            fpDg = FastRoundI64((double)(gEnd - gCur) * (double)invDx * 65536.0);
                            fpDb = FastRoundI64((double)(bEnd - bCur) * (double)invDx * 65536.0);
                            fpDa = FastRoundI64((double)(aEnd - aCur) * (double)invDx * 65536.0);
                        }
                        EmitLinearSpan(px, px + spanLen - 1, idxCur, zCur, uCurS, vCurS, spDuS, spDvS,
                                       false, 0, 0, kZeroUV, kZeroUV, kZeroUV, kZeroUV, false, nullptr, nullptr,
                                       fpR, fpG, fpB, fpA, fpDr, fpDg, fpDb, fpDa);
                        px += spanLen;
                        if (px > sx1) break;
                        idxCur += (size_t)spanLen;
                        zCur += dz * (double)spanLen;
                        q = qEnd; uqS = uqEndS; vqS = vqEndS; uCurS = uEndS; vCurS = vEndS;
                        if (smoothRas) {
                            rq = rqEnd; gq = gqEnd; bq = bqEnd; aq = aqEnd;
                            rCur = rEnd; gCur = gEnd; bCur = bEnd; aCur = aEnd;
                            fpR = FastFloor64((double)rCur * 65536.0); fpG = FastFloor64((double)gCur * 65536.0);
                            fpB = FastFloor64((double)bCur * 65536.0); fpA = FastFloor64((double)aCur * 65536.0);
                        }
                    }
                } else {
                    float uq[8] = {}, vq[8] = {}, uCur[8] = {}, vCur[8] = {};
                    for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                        uq[t] = b0_0 * (v0.u[t] * v0.invW) + b1_0 * (v1.u[t] * v1.invW) + b2_0 * (v2.u[t] * v2.invW);
                        vq[t] = b0_0 * (v0.v[t] * v0.invW) + b1_0 * (v1.v[t] * v1.invW) + b2_0 * (v2.v[t] * v2.invW);
                        uCur[t] = uq[t] * w; vCur[t] = vq[t] * w;
                    }
                    while (px <= sx1) {
                        const int32_t rem = sx1 - px + 1;
                        if (rem == 1) {
                            EmitLinearSpan(px, px, idxCur, zCur, 0.0f, 0.0f, 0.0f, 0.0f, false, 0, 0,
                                           uCur, vCur, kZeroUV, kZeroUV, false, nullptr, nullptr,
                                           fpR, fpG, fpB, fpA, 0, 0, 0, 0);
                            break;
                        }
                        int32_t spanLen, dxEnd;
                        PickSpan(rem, spanLen, dxEnd);
                        const float dF = (float)dxEnd, invDx = kInvSpan[dxEnd];
                        const float qEnd = (std::max)(1e-6f, q + dF * dq), wEnd = 1.0f / qEnd;
                        float uqEnd[8] = {}, vqEnd[8] = {}, uEnd[8] = {}, vEnd[8] = {}, spDu[8] = {}, spDv[8] = {};
                        for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                            uqEnd[t] = uq[t] + dF * duq[t]; vqEnd[t] = vq[t] + dF * dvq[t];
                            uEnd[t] = uqEnd[t] * wEnd; vEnd[t] = vqEnd[t] * wEnd;
                            spDu[t] = (uEnd[t] - uCur[t]) * invDx; spDv[t] = (vEnd[t] - vCur[t]) * invDx;
                        }
                        float rEnd = 0.0f, gEnd = 0.0f, bEnd = 0.0f, aEnd = 0.0f, rqEnd = 0.0f, gqEnd = 0.0f, bqEnd = 0.0f, aqEnd = 0.0f;
                        int64_t fpDr = 0, fpDg = 0, fpDb = 0, fpDa = 0;
                        if (smoothRas) {
                            rqEnd = rq + dF * drq; gqEnd = gq + dF * dgq; bqEnd = bq + dF * dbq; aqEnd = aq + dF * daq;
                            rEnd = rqEnd * wEnd; gEnd = gqEnd * wEnd; bEnd = bqEnd * wEnd; aEnd = aqEnd * wEnd;
                            fpDr = FastRoundI64((double)(rEnd - rCur) * (double)invDx * 65536.0);
                            fpDg = FastRoundI64((double)(gEnd - gCur) * (double)invDx * 65536.0);
                            fpDb = FastRoundI64((double)(bEnd - bCur) * (double)invDx * 65536.0);
                            fpDa = FastRoundI64((double)(aEnd - aCur) * (double)invDx * 65536.0);
                        }
                        EmitLinearSpan(px, px + spanLen - 1, idxCur, zCur, 0.0f, 0.0f, 0.0f, 0.0f, false, 0, 0,
                                       uCur, vCur, spDu, spDv, false, nullptr, nullptr,
                                       fpR, fpG, fpB, fpA, fpDr, fpDg, fpDb, fpDa);
                        px += spanLen;
                        if (px > sx1) break;
                        idxCur += (size_t)spanLen;
                        zCur += dz * (double)spanLen;
                        q = qEnd;
                        for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) { uq[t] = uqEnd[t]; vq[t] = vqEnd[t]; uCur[t] = uEnd[t]; vCur[t] = vEnd[t]; }
                        if (smoothRas) {
                            rq = rqEnd; gq = gqEnd; bq = bqEnd; aq = aqEnd;
                            rCur = rEnd; gCur = gEnd; bCur = bEnd; aCur = aEnd;
                            fpR = FastFloor64((double)rCur * 65536.0); fpG = FastFloor64((double)gCur * 65536.0);
                            fpB = FastFloor64((double)bCur * 65536.0); fpA = FastFloor64((double)aCur * 65536.0);
                        }
                    }
                }
            } else {
                float w0 = (float)w0D, w1 = (float)w1D;
                size_t idx = idx0;
                for (int32_t x = sx0; x <= sx1; ++x, ++idx, w0 += dw0, w1 += dw1) {
                    const float b0 = std::max(0.0f, w0 * invAreaF), b1 = std::max(0.0f, w1 * invAreaF), b2 = std::max(0.0f, 1.0f - b0 - b1);
                    const bool needZ = st.zEnable || FogActive(st);
                    const uint32_t z24 = needZ ? (tri.flatZ ? tri.flatZ24 : FloatZToZ24((double)v2.sz + (double)b0 * ((double)v0.sz - (double)v2.sz) + (double)b1 * ((double)v1.sz - (double)v2.sz))) : 0u;
                    if (st.zEnable && !ZPass24(z24, efbDepth24[idx], st.zFunc)) continue;
                    int32_t dynRas[4]; const int32_t* rasPtr = flatRas; float iu[8] = {}, iv[8] = {};
                    int32_t dynRas1[4]; const int32_t* ras1Ptr = flatRas1;
                    const float iw0 = b0 * v0.invW, iw1 = b1 * v1.invW, iw2 = b2 * v2.invW, iwSum = iw0 + iw1 + iw2;
                    const float w = (std::abs(iwSum) > 1e-8f) ? (1.0f / iwSum) : 1.0f, p0 = iw0 * w, p1 = iw1 * w, p2 = iw2 * w;
                    if (smoothRas) {
                        dynRas[0] = (int32_t)std::clamp(p0 * r0 + p1 * r1 + p2 * r2, 0.0f, 255.0f);
                        dynRas[1] = (int32_t)std::clamp(p0 * g0 + p1 * g1 + p2 * g2, 0.0f, 255.0f);
                        dynRas[2] = (int32_t)std::clamp(p0 * b0c + p1 * b1c + p2 * b2c, 0.0f, 255.0f);
                        dynRas[3] = (int32_t)std::clamp(p0 * a0 + p1 * a1 + p2 * a2, 0.0f, 255.0f);
                        rasPtr = dynRas;
                    }
                    if (st.needRas1) {
                        for (int k = 0; k < 4; ++k) dynRas1[k] = (int32_t)std::clamp(p0 * v0.c1[k] + p1 * v1.c1[k] + p2 * v2.c1[k], 0.0f, 255.0f);
                        ras1Ptr = dynRas1;
                    }
                    for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) { iu[t] = p0 * v0.u[t] + p1 * v1.u[t] + p2 * v2.u[t]; iv[t] = p0 * v0.v[t] + p1 * v1.v[t] + p2 * v2.v[t]; }
                    float duDx[8] = {}, dvDx[8] = {}, duDy[8] = {}, dvDy[8] = {};
                    if (mipPath) {
                        if (tri.affine) {
                            for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                                duDx[t] = affDuDx[t]; duDy[t] = affDuDy[t]; dvDx[t] = affDvDx[t]; dvDy[t] = affDvDy[t];
                            }
                        } else {
                            for (uint8_t t = 0; t < 8; ++t) if (st.usedTcMask & (1u << t)) {
                                duDx[t] = (mipDuqDx[t] - iu[t] * mipDqDx) * w;
                                dvDx[t] = (mipDvqDx[t] - iv[t] * mipDqDx) * w;
                                duDy[t] = (mipDuqDy[t] - iu[t] * mipDqDy) * w;
                                dvDy[t] = (mipDvqDy[t] - iv[t] * mipDqDy) * w;
                            }
                        }
                    }
                    uint8_t px[4];
                    if (mipPath) EvaluateTEV(st, rasPtr, ras1Ptr, iu, iv, duDx, dvDx, duDy, dvDy, px);
                    else EvaluateTEV(st, rasPtr, ras1Ptr, iu, iv, px);
                    if (st.alphaAlways || AlphaPass(px[3], st)) { if (st.zEnable && st.zUpdate) efbDepth24[idx] = z24; WriteColorEFB(idx, st, px, z24); }
                }
            }
        }
    }

    void FlushRasterBatch() {
        if (pendingTris.empty()) return;
        g_Prof.gxFlushes++;
        if (batchPerspTris) { g_Prof.perspPx.fetch_add(batchPerspTris, std::memory_order_relaxed); batchPerspTris = 0; }
        if (batchSlowTevTris) { g_Prof.slowTevPx.fetch_add(batchSlowTevTris, std::memory_order_relaxed); batchSlowTevTris = 0; }
        uint64_t gr0 = ProfUs();
        // Backend hardware (DirectX 12 su Windows): rasterizzazione + TEV sulla GPU.
        // SubmitTriangles e' tutto-o-niente: se rifiuta, il batch va al rasterizzatore CPU.
        if (HwActive()) {
            bool cpuCurrent = true;
            if (hwCpuDirty) {
                cpuCurrent = hwBackend->UploadEfb(efbColor.data(), efbDepth24.data(), efbW, efbH);
                if (cpuCurrent) hwCpuDirty = false;
            }
            if (cpuCurrent) {
                BuildHwSubmission();
                if (hwBackend->SubmitTriangles(hwTrisScratch.data(), hwTrisScratch.size(),
                                               hwStatesScratch.data(), hwStatesScratch.size(),
                                               efbW, efbH)) {
                    pendingTris.clear();
                    pendingStates.clear();
                    totalBboxPx = 0;
                    batchMinY = (int32_t)efbH;
                    batchMaxY = -1;
                    stateDirty = true;
                    hwGpuDirty = true;
                    g_Prof.usGxRaster += ProfUs() - gr0;
                    return;
                }
            }
        }
        const bool tryWorkers = !workers.empty() && batchMinY <= batchMaxY && totalBboxPx >= 65536;
        bool ranWorkers = false;
        if (tryWorkers) {
            std::memset(stripCounts, 0, sizeof(stripCounts));
            const uint32_t nTris = (uint32_t)pendingTris.size();
            for (uint32_t ti = 0; ti < nTris; ++ti) {
                const auto& t = pendingTris[ti];
                if (t.minY > t.maxY) continue;
                const uint32_t s0 = (uint32_t)t.minY / (uint32_t)STRIP_H;
                const uint32_t s1 = std::min<uint32_t>(NUM_STRIPS - 1, (uint32_t)t.maxY / (uint32_t)STRIP_H);
                for (uint32_t s = s0; s <= s1; ++s) ++stripCounts[s];
            }
            activeStrips.clear();
            uint32_t totalRefs = 0;
            for (uint32_t s = 0; s < NUM_STRIPS; ++s) {
                stripOffsets[s] = totalRefs;
                stripCursor[s] = totalRefs;
                if (stripCounts[s]) { activeStrips.push_back(s); totalRefs += stripCounts[s]; }
            }
            stripOffsets[NUM_STRIPS] = totalRefs;
            if (activeStrips.size() >= 4) {
                uint64_t rp0 = ProfUs();
                if (stripTriIdx.size() < totalRefs) stripTriIdx.resize(totalRefs);
                for (uint32_t ti = 0; ti < nTris; ++ti) {
                    const auto& t = pendingTris[ti];
                    if (t.minY > t.maxY) continue;
                    const uint32_t s0 = (uint32_t)t.minY / (uint32_t)STRIP_H;
                    const uint32_t s1 = std::min<uint32_t>(NUM_STRIPS - 1, (uint32_t)t.maxY / (uint32_t)STRIP_H);
                    for (uint32_t s = s0; s <= s1; ++s) stripTriIdx[stripCursor[s]++] = ti;
                }
                poolTotalStrips = (uint32_t)activeStrips.size();
                poolNextStrip.store(0, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lk(poolMtx);
                    workersActive.store((uint32_t)workers.size(), std::memory_order_release);
                    ++workEpoch;
                }
                poolCvWork.notify_all();
                uint64_t rm0 = ProfUs();
                uint64_t localPx = 0;
                RunPoolStrips(localPx);
                g_Prof.usRastMainWork += ProfUs() - rm0;
                if (workersActive.load(std::memory_order_acquire) != 0u) {
                    std::unique_lock<std::mutex> lk(poolMtx);
                    poolCvDone.wait(lk, [&] { return workersActive.load(std::memory_order_acquire) == 0u; });
                }
                g_Prof.usRastPar += ProfUs() - rp0;
                ++g_Prof.flPar;
                g_Prof.pxCount += localPx;
                for (uint64_t px : workerPx) g_Prof.pxCount += px;
                ranWorkers = true;
            }
        }
        if (!ranWorkers) {
            uint64_t rs0 = ProfUs();
            uint64_t localPx = 0;
            const int32_t y0 = std::max<int32_t>(0, batchMinY);
            const int32_t y1 = std::min<int32_t>((int32_t)efbH, batchMaxY + 1);
            for (const auto& tri : pendingTris) {
                RasterizeTriSlice(tri, pendingStates[tri.stateIdx], y0, y1, localPx);
            }
            g_Prof.pxCount += localPx;
            g_Prof.usRastSeq += ProfUs() - rs0;
            ++g_Prof.flSeq;
        }
        pendingTris.clear();
        pendingStates.clear();
        totalBboxPx = 0;
        batchMinY = (int32_t)efbH;
        batchMaxY = -1;
        stateDirty = true;
        g_Prof.usGxRaster += ProfUs() - gr0;
    }

    void ExecuteEFBCopy(uint32_t val) {
        FlushRasterBatch();
        // La copia EFB->XFB/GX_CopyTex legge efbColor: in modalita' HW prima il readback GPU.
        SyncHwToCpu();
        uint64_t gc0 = ProfUs();
        bool clearAfter = ((val >> 11) & 1) != 0;
        bool copyToXfb  = ((val >> 14) & 1) != 0;

        if (copyToXfb && xfbCopyDstAddr != 0) {
            uint32_t w = std::min<uint32_t>(efbCopySrcW, EFB_MAX_W - std::min(efbCopySrcX, EFB_MAX_W));
            uint32_t h = std::min<uint32_t>(efbCopySrcH, EFB_MAX_H - std::min(efbCopySrcY, EFB_MAX_H));
            uint32_t stride = xfbCopyStrideBytes ? xfbCopyStrideBytes : (w * 2);
            uint8_t* dstBase = GuestPtrMut(xfbCopyDstAddr, (size_t)h * stride);
            if (dstBase && w >= 2 && h > 0) {
                const uint32_t n = internalScale * internalScale;
                const uint32_t topWeight = (copyFilterLo & 63u) + ((copyFilterLo >> 6) & 63u);
                const uint32_t midWeight = ((copyFilterLo >> 12) & 63u) + ((copyFilterLo >> 18) & 63u) + (copyFilterHi & 63u);
                const uint32_t bottomWeight = ((copyFilterHi >> 6) & 63u) + ((copyFilterHi >> 12) & 63u);
                const int minY = (val & 1u) ? (int)efbCopySrcY : 0;
                const int maxY = (val & 2u) ? (int)(efbCopySrcY + h - 1) : (int)EFB_MAX_H - 1;
                auto SampleLogical = [&](uint32_t x, uint32_t y) {
                    const uint32_t sx = (efbCopySrcX + x) * internalScale;
                    const uint32_t sy = y * internalScale;
                    uint32_t sr = 0, sg = 0, sb = 0;
                    for (uint32_t yy = 0; yy < internalScale; ++yy) {
                        const uint32_t* rowp = &efbColor[(size_t)std::min<uint32_t>(sy + yy, efbH - 1) * efbW];
                        for (uint32_t xx = 0; xx < internalScale; ++xx) {
                            const uint32_t p = rowp[std::min<uint32_t>(sx + xx, efbW - 1)];
                            sr += p & 0xFF; sg += (p >> 8) & 0xFF; sb += (p >> 16) & 0xFF;
                        }
                    }
                    return (sr / n) | ((sg / n) << 8) | ((sb / n) << 16);
                };
                auto SampleFiltered = [&](uint32_t x, uint32_t y) {
                    const int sy = (int)(efbCopySrcY + y);
                    const uint32_t mid = SampleLogical(x, (uint32_t)sy);
                    if (!topWeight && !bottomWeight && midWeight == 64) return mid;
                    const uint32_t top = topWeight ? SampleLogical(x, (uint32_t)std::clamp(sy - 1, minY, maxY)) : 0u;
                    const uint32_t bottom = bottomWeight ? SampleLogical(x, (uint32_t)std::clamp(sy + 1, minY, maxY)) : 0u;
                    uint32_t result = 0;
                    for (int shift = 0; shift < 24; shift += 8) {
                        const uint32_t sum = ((top >> shift) & 255u) * topWeight +
                                             ((mid >> shift) & 255u) * midWeight +
                                             ((bottom >> shift) & 255u) * bottomWeight;
                        result |= std::min((sum >> 6) & 0x1FFu, 255u) << shift;
                    }
                    return result;
                };
                for (uint32_t y = 0; y < h; ++y) {
                    uint8_t* row = dstBase + (size_t)y * stride;
                    for (uint32_t x = 0; x + 1 < w; x += 2) {
                        const uint32_t p0 = SampleFiltered(x, y), p1 = SampleFiltered(x + 1, y);
                        const int r0 = p0 & 255u, g0 = (p0 >> 8) & 255u, b0 = (p0 >> 16) & 255u;
                        const int r1 = p1 & 255u, g1 = (p1 >> 8) & 255u, b1 = (p1 >> 16) & 255u;
                        const int rAvg = (r0 + r1) >> 1, gAvg = (g0 + g1) >> 1, bAvg = (b0 + b1) >> 1;

                        const uint32_t y0 = (uint32_t)(16 + ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8));
                        const uint32_t y1 = (uint32_t)(16 + ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8));
                        const uint32_t u  = (uint32_t)(128 + ((-38 * rAvg - 74 * gAvg + 112 * bAvg + 128) >> 8));
                        const uint32_t v  = (uint32_t)(128 + ((112 * rAvg - 94 * gAvg - 18 * bAvg + 128) >> 8));

                        const uint32_t yuyv = y0 | (u << 8) | (y1 << 16) | (v << 24);
                        std::memcpy(row + x * 2, &yuyv, 4);
                    }
                }
                if (onXfbCopy) onXfbCopy(xfbCopyDstAddr, "GX_CopyDisp");
                g_Prof.xfbCount.fetch_add(1, std::memory_order_relaxed);
            }
        } else if (!copyToXfb && xfbCopyDstAddr != 0) {
            // GX_CopyTex: encode EFB into a tiled texture in guest RAM (GX copy formats).
            const uint32_t tf = (val >> 3) & 0xFu;
            const uint32_t fmt = tf / 2 + (tf & 1) * 8;
            const bool halfScale = ((val >> 9) & 1u) != 0;
            const bool isIntensity = ((val >> 15) & 1u) != 0;
            const bool hasAlpha = (efbPixelFormat == 1); // RGBA6_Z24; RGB8/565 copies ignore EFB alpha
            uint32_t blkW = 0, blkH = 0, blockBytes = 0;
            switch (fmt) {
                case 0:  blkW = 8; blkH = 8; blockBytes = 32; break; // I4/R4
                case 1: case 2: case 7: case 8: case 9: case 10:
                         blkW = 8; blkH = 4; blockBytes = 32; break; // 8bpp
                case 3: case 4: case 5: case 11: case 12:
                         blkW = 4; blkH = 4; blockBytes = 32; break; // 16bpp
                case 6:  blkW = 4; blkH = 4; blockBytes = 64; break; // RGBA8
                default: break;
            }
            const uint32_t w = std::min<uint32_t>(efbCopySrcW, EFB_MAX_W - std::min(efbCopySrcX, EFB_MAX_W));
            const uint32_t h = std::min<uint32_t>(efbCopySrcH, EFB_MAX_H - std::min(efbCopySrcY, EFB_MAX_H));
            if (blkW != 0 && w > 0 && h > 0) {
                const uint32_t dstW = halfScale ? ((w + 1) >> 1) : w;
                const uint32_t dstH = halfScale ? ((h + 1) >> 1) : h;
                const uint32_t bw = (dstW + blkW - 1) / blkW;
                const uint32_t bh = (dstH + blkH - 1) / blkH;
                const size_t tightStride = (size_t)bw * blockBytes;
                const size_t stride = xfbCopyStrideBytes ? (size_t)xfbCopyStrideBytes : tightStride;
                const size_t copyBytes = (size_t)(bh - 1) * stride + tightStride;
                uint8_t* dst = GuestPtrMut(xfbCopyDstAddr, copyBytes);
                if (dst) {
                    auto Convert6 = [](uint32_t v6) -> uint8_t { return (uint8_t)((v6 << 2) | (v6 >> 4)); };
                    auto Sample = [&](uint32_t px, uint32_t py, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) {
                        // Each output texel covers halfScale*internalScale source pixels per axis.
                        const uint32_t step = halfScale ? 2u : 1u;
                        const uint32_t n = step * internalScale;
                        const uint32_t sx = (efbCopySrcX + px * step) * internalScale;
                        const uint32_t sy = (efbCopySrcY + py * step) * internalScale;
                        uint32_t sum[4] = {};
                        for (uint32_t yy = 0; yy < n; ++yy) {
                            const uint32_t* rowp = &efbColor[(size_t)std::min<uint32_t>(sy + yy, efbH - 1) * efbW];
                            for (uint32_t xx = 0; xx < n; ++xx) {
                                const uint32_t c = rowp[std::min<uint32_t>(sx + xx, efbW - 1)];
                                for (int k = 0; k < 4; ++k) {
                                    const uint32_t ch = (c >> (8 * k)) & 0xFFu;
                                    sum[k] += hasAlpha ? (ch >> 2) : ch;
                                }
                            }
                        }
                        const uint32_t count = n * n;
                        uint32_t v[4];
                        for (int k = 0; k < 4; ++k) v[k] = hasAlpha ? Convert6(sum[k] / count) : (sum[k] / count);
                        r = (uint8_t)v[0]; g = (uint8_t)v[1]; b = (uint8_t)v[2];
                        a = hasAlpha ? (uint8_t)v[3] : 255;
                    };
                    for (uint32_t ty = 0; ty < bh; ++ty) for (uint32_t tx = 0; tx < bw; ++tx) {
                        uint8_t* tile = dst + (size_t)ty * stride + (size_t)tx * blockBytes;
                        for (uint32_t y = 0; y < blkH; ++y) for (uint32_t x = 0; x < blkW; ++x) {
                            const uint32_t px = tx * blkW + x, py = ty * blkH + y;
                            uint8_t r = 0, g = 0, b = 0, a = 0;
                            if (px < dstW && py < dstH) Sample(px, py, r, g, b, a);
                            const uint8_t ir = isIntensity ? (uint8_t)((4096 + 66 * r + 129 * g + 25 * b) >> 8) : r;
                            switch (fmt) {
                                case 0: { // R4/I4: two texels per byte
                                    const uint32_t bi = (y * 8 + x) >> 1;
                                    const uint8_t nib = (uint8_t)((ir >> 4) & 0xF);
                                    if ((x & 1) == 0) tile[bi] = (uint8_t)(nib << 4);
                                    else tile[bi] |= nib;
                                    break;
                                }
                                case 1: case 8: tile[y * 8 + x] = ir; break;               // R8 / R8_0x8
                                case 2: tile[y * 8 + x] = (uint8_t)((a & 0xF0) | (ir >> 4)); break; // RA4
                                case 7: tile[y * 8 + x] = a; break;                        // A8
                                case 9: tile[y * 8 + x] = g; break;                        // G8
                                case 10: tile[y * 8 + x] = b; break;                       // B8
                                case 3: case 4: case 5: case 11: case 12: {                // 16bpp
                                    uint32_t v = 0;
                                    if (fmt == 3) v = ((uint32_t)a << 8) | ir;
                                    else if (fmt == 4) v = ((uint32_t)(r << 8) & 0xF800u) | ((uint32_t)(g << 3) & 0x07E0u) | ((uint32_t)(b >> 3) & 0x001Fu);
                                    else if (fmt == 5) v = (a >= 224) ? (0x8000u | ((uint32_t)(r << 7) & 0x7C00u) | ((uint32_t)(g << 2) & 0x03E0u) | ((uint32_t)(b >> 3) & 0x001Fu))
                                                                     : (((uint32_t)(a << 7) & 0x7000u) | ((uint32_t)(r << 4) & 0x0F00u) | (uint32_t)(g & 0x00F0u) | ((uint32_t)(b >> 4) & 0x000Fu));
                                    else if (fmt == 11) v = ((uint32_t)g << 8) | r;
                                    else v = ((uint32_t)b << 8) | g;
                                    const size_t o = (size_t)(y * 4 + x) * 2;
                                    tile[o] = (uint8_t)(v >> 8); tile[o + 1] = (uint8_t)v;
                                    break;
                                }
                                default: { // fmt 6: RGBA8 (4x4, AR then GB)
                                    const size_t o = (size_t)(y * 4 + x) * 2;
                                    tile[o] = a; tile[o + 1] = r;
                                    tile[32 + o] = g; tile[32 + o + 1] = b;
                                    break;
                                }
                            }
                        }
                    }
                    const uint64_t copyStart = xfbCopyDstAddr;
                    const uint64_t copyEnd = copyStart + (uint64_t)copyBytes;
                    auto SpanOverlaps = [&](uint64_t start, uint64_t len) {
                        return len > 0 && start < copyEnd && copyStart < start + len;
                    };
                    for (auto it = texCache.begin(); it != texCache.end(); ) {
                        const auto& c = it->second;
                        bool hit = SpanOverlaps((uint64_t)c->addr, (uint64_t)c->byteLen);
                        if (!hit) {
                            for (const auto& m : c->mips) {
                                if (SpanOverlaps((uint64_t)c->addr + (uint64_t)m.offset, (uint64_t)m.byteLen)) { hit = true; break; }
                            }
                        }
                        if (hit) {
                            it = texCache.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
            }
        }

        if (clearAfter) {
            uint32_t cc = clearColor[0] | (clearColor[1] << 8) | (clearColor[2] << 16) | ((uint32_t)clearColor[3] << 24);
            cc = QuantizeEfbColor(cc, efbPixelFormat, false, 0, 0);
#if defined(_MSC_VER)
            __stosd(reinterpret_cast<unsigned long*>(efbColor.data()), cc, efbColor.size());
            __stosd(reinterpret_cast<unsigned long*>(efbDepth24.data()), clearZ, efbDepth24.size());
#else
            std::fill(efbColor.begin(), efbColor.end(), cc);
            std::fill(efbDepth24.begin(), efbDepth24.end(), clearZ);
#endif
            // Stesso clear sul render target GPU, cosi' CPU e GPU restano coerenti.
            if (HwActive() && hwBackend->ClearEfb(cc, clearZ, efbW, efbH)) {
                hwCpuDirty = false;
                hwGpuDirty = true;
            }
        }
        if (texCache.size() > 4096) {
            texCache.clear();
        }
        g_Prof.usGxCopy += ProfUs() - gc0;
    }
};

} // namespace WiiPort
