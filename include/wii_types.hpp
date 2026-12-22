#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
#include "platform_compat.hpp"
#endif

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

#ifndef WII_BUILD_COMMIT
#define WII_BUILD_COMMIT unknown
#endif
#define WII_STR_IMPL(x) #x
#define WII_STR(x) WII_STR_IMPL(x)
#if defined(__GNUC__) || defined(__clang__)
inline const char kWiiBuildCommit[] __attribute__((used)) = WII_STR(WII_BUILD_COMMIT);
#else
inline const char kWiiBuildCommit[] = WII_STR(WII_BUILD_COMMIT);
#endif
inline std::string BuildCommit() { return kWiiBuildCommit; }


inline uint64_t GetTimeBaseTicks() {
#ifdef _WIN32
    static LARGE_INTEGER freq;
    static bool init = (QueryPerformanceFrequency(&freq), true);
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (uint64_t)((double)counter.QuadPart * (60750000.0 / (double)freq.QuadPart));
#else
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    const auto ns = duration_cast<nanoseconds>(steady_clock::now() - start).count();
    return (uint64_t)((double)ns * 0.06075);
#endif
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
#elif defined(__x86_64__) || defined(__i386__)
    return __builtin_ia32_rdtsc();
#else
    return GetTimeBaseTicks();
#endif
}

inline uint64_t ProfUs() {
#ifdef _WIN32
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1000000.0 / (double)f.QuadPart);
#else
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return (uint64_t)duration_cast<microseconds>(steady_clock::now() - start).count();
#endif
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

// Presentazione di un XFB interlacciato *a campo singolo*, cioe' il caso normale in cui
// entrambi i campi vivono nello stesso buffer (libogc: TFBL == BFBL): il frame completo e'
// gia' in memoria e sono il VI (o Dolphin) a comporre i due campi.
enum class XfbDeinterlace : uint8_t {
    Weave = 0, // default: frame intero 1:1, nessuna riga scartata (comportamento Dolphin)
    Bob   = 1  // opzionale: raddoppia le righe del solo campo corrente (niente righe nere)
};

inline XfbDeinterlace ParseXfbDeinterlace(const std::string& value, bool* ok = nullptr) {
    std::string v;
    for (char c : value) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        v += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
    }
    const bool weave = (v.empty() || v == "0" || v == "weave" || v == "off" || v == "none" ||
                        v == "auto" || v == "progressivo" || v == "progressive");
    const bool bob = (v == "1" || v == "bob" || v == "linea" || v == "line" || v == "doubling");
    if (ok) *ok = (weave || bob);
    return bob ? XfbDeinterlace::Bob : XfbDeinterlace::Weave;
}

// Riga sorgente nel buffer XFB per la riga `outRow` di un frame interlacciato a campo
// singolo. In Weave la mappatura e' 1:1 (tutte le righe, entrambi i campi); in Bob ogni
// riga del campo corrente viene duplicata su due righe di uscita.
inline uint32_t ViFrameSourceLine(uint32_t outRow, uint32_t fbHeight, XfbDeinterlace mode, bool topField) {
    if (fbHeight == 0) return 0;
    uint32_t src = outRow;
    if (mode == XfbDeinterlace::Bob) src = ViFieldSourceLine(outRow >> 1, topField);
    return (src < fbHeight) ? src : (fbHeight - 1u);
}

// Direct XFB writes need a periodic refresh even when the VI sequence is unchanged.
inline constexpr bool XfbRefreshDue(uint64_t now, uint64_t lastPresent) {
    return now - lastPresent >= 16u;
}

// Converte un XFB YUYV 4:2:2 in RGBA8 con R nel byte basso (layout dell'upload D3D12).
// `dst` ha `dstStrideWords` uint32 per riga; le righe scritte sono quelle del frame
// (fbHeight) oppure meta' in fieldMode (il solo campo corrente). Nessuna riga viene
// riempita di nero: vedere ViFrameSourceLine per la differenza weave/bob.
// Ritorna il numero di righe scritte.
inline uint32_t ConvertXfbToRgba(const uint8_t* xfb, uint32_t fbWidth, uint32_t fbHeight,
                                 uint32_t* dst, uint32_t dstStrideWords,
                                 bool fieldMode, bool fieldIsTop,
                                 XfbDeinterlace mode, bool topField) {
    if (!xfb || !dst || fbWidth == 0u || fbHeight == 0u) return 0u;
    const uint32_t rows = fieldMode ? ViFieldRows(fbHeight) : fbHeight;
    const bool bob = (!fieldMode && mode == XfbDeinterlace::Bob);
    const size_t srcStride = (size_t)fbWidth * 2u;
    for (uint32_t y = 0; y < rows; ++y) {
        const uint32_t srcRow = fieldMode ? ViFieldSourceLine(y, fieldIsTop)
                               : bob ? ViFrameSourceLine(y, fbHeight, XfbDeinterlace::Bob, topField)
                                     : y;
        const uint8_t* q = xfb + (size_t)srcRow * srcStride;
        uint32_t* pDst = dst + (size_t)y * (size_t)dstStrideWords;
        for (uint32_t x = 0; x + 1u < fbWidth; x += 2u) {
            const uint32_t y0 = q[0];
            const uint32_t u  = q[1];
            const uint32_t y1 = q[2];
            const uint32_t v  = q[3];
            q += 4;
            if ((y0 | u | y1 | v) == 0) { // memoria non inizializzata: nero pieno
                pDst[x]     = 0xFF000000u;
                pDst[x + 1] = 0xFF000000u;
                continue;
            }
            int c0 = (int)y0 - 16; if (c0 < 0) c0 = 0;
            int c1 = (int)y1 - 16; if (c1 < 0) c1 = 0;
            const int d = (int)u - 128;
            const int e = (int)v - 128;
            const int cb = 516 * d + 128;
            const int cg = -100 * d - 208 * e + 128;
            const int cr = 409 * e + 128;
            auto Clamp8 = [](int v8) -> uint32_t {
                return (uint32_t)((v8 < 0) ? 0 : ((v8 > 255) ? 255 : v8));
            };
            const int y0c = 298 * c0;
            pDst[x] = 0xFF000000u |
                      (Clamp8((y0c + cb) >> 8) << 16) |
                      (Clamp8((y0c + cg) >> 8) << 8) |
                       Clamp8((y0c + cr) >> 8);
            const int y1c = 298 * c1;
            pDst[x + 1] = 0xFF000000u |
                          (Clamp8((y1c + cb) >> 8) << 16) |
                          (Clamp8((y1c + cg) >> 8) << 8) |
                           Clamp8((y1c + cr) >> 8);
        }
        if ((fbWidth & 1u) != 0u) {
            // Larghezza dispari: l'ultimo pixel ha la crominanza nel byte successivo alla
            // riga (gruppo YUYV troncato), quindi si usa solo la luma con croma neutra:
            // resta visibile invece di diventare nero e non legge oltre il buffer.
            const uint32_t x = fbWidth - 1u;
            const uint32_t yy = xfb[(size_t)srcRow * srcStride + (size_t)x * 2u];
            if (yy == 0u) {
                pDst[x] = 0xFF000000u;
            } else {
                int c = (int)yy - 16; if (c < 0) c = 0;
                const uint32_t v8 = (uint32_t)((298 * c + 128) >> 8);
                const uint32_t g8 = (v8 > 255u) ? 255u : v8;
                pDst[x] = 0xFF000000u | (g8 << 16) | (g8 << 8) | g8;
            }
        }
    }
    return rows;
}

} // namespace WiiPort
