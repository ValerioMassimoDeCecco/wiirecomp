#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <mutex>
#include <cstdio>
#include <iostream>
#include <windows.h>

#if defined(_MSC_VER)
    #include <intrin.h>
    #define WII_BYTESWAP16(val) _byteswap_ushort(val)
    #define WII_BYTESWAP32(val) _byteswap_ulong(val)
    #define WII_BYTESWAP64(val) _byteswap_uint64(val)
#else
    #define WII_BYTESWAP16(val) __builtin_bswap16(val)
    #define WII_BYTESWAP32(val) __builtin_bswap32(val)
    #define WII_BYTESWAP64(val) __builtin_bswap64(val)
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

} // namespace WiiPort
