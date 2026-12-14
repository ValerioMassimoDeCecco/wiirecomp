#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <iostream>
#include <windows.h>

#if defined(_MSC_VER)
    #include <intrin.h>
    #define WII_BYTESWAP16(val) _byteswap_ushort(val)
    #define WII_BYTESWAP32(val) _byteswap_ulong(val)
    #define WII_BYTESWAP64(val) _byteswap_uint64(val)
    #define WII_FORCEINLINE __forceinline
    #define WII_NOINLINE    __declspec(noinline)
#else
    #define WII_BYTESWAP16(val) __builtin_bswap16(val)
    #define WII_BYTESWAP32(val) __builtin_bswap32(val)
    #define WII_BYTESWAP64(val) __builtin_bswap64(val)
    #define WII_FORCEINLINE inline __attribute__((always_inline))
    #define WII_NOINLINE    __attribute__((noinline))
#endif

namespace WiiPort {

inline void Log(const std::string& msg) {
    static std::mutex s_LogMutex;
    std::lock_guard<std::mutex> lock(s_LogMutex);
    static FILE* f = fopen("native_runtime.log", "a");
    if (f) {
        fprintf(f, "%s\n", msg.c_str());
        fflush(f);
    }
    OutputDebugStringA((msg + "\n").c_str());
}

// Come Log(), ma scrive anche sulla console visibile all'utente (per gli eventi importanti)
inline void LogConsole(const std::string& msg) {
    Log(msg);
    std::cout << msg << std::endl;
}

struct PPCLongJmpException {
    uint32_t targetLr;
};

inline std::string HexStr(uint32_t val) {
    char buf[16];
    snprintf(buf, sizeof(buf), "0x%08X", val);
    return std::string(buf);
}


inline uint64_t GetTimeBaseTicks() {
    static LARGE_INTEGER freq;
    static bool init = (QueryPerformanceFrequency(&freq), true);
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (uint64_t)((double)counter.QuadPart * (60750000.0 / (double)freq.QuadPart));
}

// Rappresentazione del registro a 64-bit / Paired-Single SIMD (modello Broadway PSE=1)
struct alignas(16) PairedSingle {
    union {
        double d;
        uint64_t u64;
        struct {
            uint32_t lo;
            uint32_t hi;
        } raw;
    };
    float ps[2]; // ps[0] = componente alta (ps0), ps[1] = componente bassa (ps1)
};

// Graphics Quantization Register (GQR) decodificato
struct GQRRegister {
    uint8_t l_scale; // Bits [31:28]: Shift di dequantizzazione per Load (2^scale)
    uint8_t l_type;  // Bits [27:24]: Tipo di dato in memoria per Load (0=float, 4=u8, 5=u16, 6=s8, 7=s16)
    uint8_t s_scale; // Bits [15:12]: Shift di quantizzazione per Store
    uint8_t s_type;  // Bits [11:8] : Tipo di dato convertito per Store

    inline void SetRaw(uint32_t val) {
        l_scale = (val >> 24) & 0x3F;
        l_type  = (val >> 16) & 0x07;
        s_scale = (val >> 8)  & 0x3F;
        s_type  = val & 0x07;
    }

    inline uint32_t GetRaw() const {
        return ((uint32_t)l_scale << 24) | ((uint32_t)l_type << 16) |
               ((uint32_t)s_scale << 8)  | (uint32_t)s_type;
    }
};

// Stato architetturale completo della CPU Broadway (PPC 750CL)
struct alignas(64) PPCContext {
    uint32_t     r[32];      // Registri General Purpose (r0 - r31)
    PairedSingle f[32];      // Registri Floating-Point / Paired Singles (f0 - f31)
    
    uint32_t     cr;         // Condition Register (8 campi da 4-bit: cr0 - cr7)
    uint32_t     lr;         // Link Register (indirizzo di ritorno chiamate)
    uint32_t     ctr;        // Count Register (cicli e salti indiretti)
    uint32_t     xer;        // Fixed-point Exception Register (carry, overflow, byte count)
    uint32_t     pc;         // Program Counter corrente
    uint32_t     fpscr;      // Floating-Point Status and Control Register
    
    GQRRegister  gqr[8];     // Registri di Quantizzazione Grafica (GQR0 - GQR7, SPR 912 - 919)

    // Registri di stato e sistema PowerPC 750CL (Broadway)
    uint32_t     msr;
    uint32_t     dar;
    uint32_t     dsisr;
    uint32_t     srr0;
    uint32_t     srr1;
    uint32_t     sprg[4];
    uint32_t     dec;
    uint32_t     ear;
    uint32_t     hid0;
    uint32_t     hid1;
    uint32_t     hid2;
    uint32_t     hid4;
    uint32_t     wpar;
    uint32_t     dmau;
    uint32_t     dmal;
    uint32_t     sdr1;
    uint32_t     l2cr;
    uint32_t     bat[16];
    uint32_t     sr[16];
    uint32_t     reserveAddr;
    bool         reserved;

    // Reset dello stato della CPU
    void Reset() {
        std::memset(r, 0, sizeof(r));
        std::memset(f, 0, sizeof(f));
        cr = 0;
        lr = 0;
        ctr = 0;
        xer = 0;
        pc = 0;
        fpscr = 0;
        for (int i = 0; i < 8; ++i) {
            gqr[i].SetRaw(0);
        }
        msr = 0x00002030u;
        dar = 0;
        dsisr = 0;
        srr0 = 0;
        srr1 = 0;
        std::memset(sprg, 0, sizeof(sprg));
        dec = 0;
        ear = 0;
        hid0 = 0;
        hid1 = 0;
        hid2 = 0;
        hid4 = 0;
        wpar = 0x0C008000u;
        dmau = 0;
        dmal = 0;
        sdr1 = 0;
        l2cr = 0;
        std::memset(bat, 0, sizeof(bat));
        std::memset(sr, 0, sizeof(sr));
        reserveAddr = 0;
        reserved = false;
    }

    // Helper per estrarre e impostare campi CR (cr0..cr7)
    inline uint32_t GetCRField(uint32_t fieldIndex) const {
        return (cr >> (28 - (fieldIndex * 4))) & 0xF;
    }

    inline void SetCRField(uint32_t fieldIndex, uint32_t val) {
        uint32_t shift = 28 - (fieldIndex * 4);
        cr = (cr & ~(0xF << shift)) | ((val & 0xF) << shift);
    }
};

extern PPCContext g_GameContext;

struct ProfCounters {
    uint64_t stepCalls = 0;
    uint64_t usSleepIdle = 0;
    uint64_t usGxProcess = 0;
    uint64_t usGxRaster = 0;
    uint64_t usGxTex = 0;
    uint64_t usGxCopy = 0;
    uint64_t triCount = 0;
    uint64_t pxCount = 0;
    uint64_t gxFlushes = 0;
    std::atomic<uint64_t> slowTevPx{0};
    std::atomic<uint64_t> perspPx{0};
    uint64_t texHits = 0;
    uint64_t texMisses = 0;
    std::atomic<uint64_t> xfbCount{0};
    uint64_t uiFrames = 0;
    uint64_t usUiRender = 0;
    uint64_t usSaveBmp = 0;
    uint64_t jitSteps = 0;
    uint64_t interpSteps = 0;
    uint64_t jitCompiles = 0;
    uint64_t jitInvals = 0;
    uint64_t stepOpCounts[64]{};
    uint64_t usWgPipe = 0, wgCalls = 0, usStep = 0, usJitRaw = 0, usAx = 0, axCalls = 0, usIrqPoll = 0;
    uint64_t dispCalls = 0, dispLoopCalls = 0;
    uint64_t usRastPar = 0, usRastMainWork = 0, usRastSeq = 0, flPar = 0, flSeq = 0;
    uint64_t peBboxPx[4]{}, peTriCnt[4]{}, tevGenTri = 0, tevGenBbox = 0;
    uint64_t xo31Counts[1024]{}, xo63Counts[1024]{};
    uint64_t cycGxProc = 0, cycWgPipe = 0, cycJit = 0, cycDispStat = 0, cycStep = 0;
};
inline ProfCounters g_Prof{};

inline uint64_t ProfCyc() {
#if defined(_MSC_VER)
    return __rdtsc();
#else
    return __builtin_ia32_rdtsc();
#endif
}

inline uint64_t ProfUs() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1000000.0 / (double)f.QuadPart);
}

// Rettangolo letterbox per presentare un contenuto con aspect `srcAspect`
// dentro una finestra winW×winH preservando le proporzioni (barre nere dai
// lati in cui il rettangolo non copre l'intera finestra).
inline bool ComputeLetterbox(uint32_t winW, uint32_t winH, float srcAspect,
                             float& outX, float& outY, float& outW, float& outH) {
    if (winW == 0 || winH == 0 || !(srcAspect > 0.0f)) return false;
    const float winAspect = (float)winW / (float)winH;
    float w = (float)winW;
    float h = (float)winH;
    if (winAspect > srcAspect) w = h * srcAspect;
    else h = w / srcAspect;
    outW = w;
    outH = h;
    outX = ((float)winW - w) * 0.5f;
    outY = ((float)winH - h) * 0.5f;
    return true;
}

// Mapping riga di output (campo) -> riga sorgente nel buffer del campo.
inline uint32_t ViFieldRows(uint32_t fbHeight) { return (fbHeight + 1u) / 2u; }
inline uint32_t ViFieldSourceLine(uint32_t fieldRow, bool isTop) {
    return fieldRow * 2u + (isTop ? 0u : 1u);
}

} // namespace WiiPort
