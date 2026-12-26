#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csetjmp>
#include <cmath>
#include <string>
#include <deque>
#include <iostream>
#include <mutex>
#include <unordered_map>
#include "wii_types.hpp"
#include "gx_fifo.hpp"
#include "ios_ipc.hpp"
#include "dol_loader.hpp"
#include "wbfs_reader.hpp"
#include "ppc_bitops.hpp"
#include "ppc_compat.hpp"

namespace WiiPort {

// Placeholder for the invalidation calls emitted by icbi and store paths.
// Static code is never generated at runtime, so there is no cache to flush.
class PPCCodeCache {
public:
    void Reset() {}
    void InvalidateRange(uint32_t) {}
    void InvalidateMem1OffsetFast(uint32_t) {}
    void InvalidateMem2OffsetFast(uint32_t) {}
};

constexpr size_t MEM1_SIZE = 128 * 1024 * 1024; // 128 MB (espanso per grandi homebrew e buffer XFB)
constexpr size_t MEM2_SIZE = 64 * 1024 * 1024; // 64 MB
constexpr uint32_t MAGIC_IRQ_RETURN = 0x80002FF0u;

inline void PPC_SetMSR(PPCContext* ctx, uint32_t newMsr);
inline void PPC_SystemCall(PPCContext* ctx, uint32_t nextPc);
inline void PPC_HandleRfi(PPCContext* ctx);

// GameCube Controller / Serial Interface (SI) pad input snapshot.
// Bitmask matches PAD: 0x1000 START, 0x0800 Y, 0x0400 X, 0x0200 B, 0x0100 A,
// 0x0040 L, 0x0020 R, 0x0010 Z, 0x0008 UP, 0x0004 DOWN, 0x0002 RIGHT, 0x0001 LEFT.
struct SiPadInput {
    uint16_t buttons = 0;
    uint8_t stickX = 128;
    uint8_t stickY = 128;
    uint8_t substickX = 128;
    uint8_t substickY = 128;
    uint8_t trigL = 0;
    uint8_t trigR = 0;
    bool connected = false;
};

class NativeWiiRuntime {
public:
    uint8_t* mem1;
    uint8_t* mem2;
    void (**dispatchTable)(PPCContext*);
    size_t registeredFunctionCount = 0;
    PPCCodeCache jit; // historical name: generated code still calls g_Memory.jit.InvalidateRange

    GXCommandProcessor gx;
    IOSIPCServer ios;
    DiscImageReader disc;

    // Indirizzo FISICO dell'XFB corrente (0 = nessun framebuffer valido ancora registrato)
    uint32_t currentFramebufferAddress = 0;
    bool frameReady = false;
    std::atomic<uint64_t> xfbSeq{0};
    std::atomic<uint16_t> wpadButtons{0};
    std::atomic<bool> guestExitRequested{false}; // exit() ospite: il main loop chiude il runtime
    uint32_t arenaLo = 0x80130000;   // inizio arena MEM1 libera (dopo il bss del DOL)

    // Dimensioni XFB correnti (aggiornate dinamicamente da VI/GX; YUYV 4:2:2, 2 byte per pixel)
    uint32_t xfbWidth  = 640;
    uint32_t xfbHeight = 480;
    inline uint32_t XfbBytes() const { return xfbWidth * xfbHeight * 2; }
    uint32_t xfbChangeLogCount = 0;
    uint32_t entryPoint = 0x80004000;
    uint32_t beamPos = 0x100;
    uint64_t viBeamEpochTb = 0; // epoca timebase per la beam position letta a tempo reale
    uint16_t dspCsr = 0;
    bool dspDmaDone = false;
    bool dspMailReady = false;
    std::deque<uint32_t> dspOutMails;
    uint16_t dspInHi = 0;
    bool dspBootExpectVec = false;
    bool dspTaskBooted = false;
    bool dspIromBootPending = false;
    bool dspAxCmdListNext = false;
    bool dspInitMailArmed = false;
    uint64_t dspInitReadyTb = 0;
    bool dspResumeArmed = false;
    uint64_t dspResumeReadyTb = 0;
    bool aiDmaArmed = false;
    uint64_t aiDmaStartTb = 0;
    uint64_t aiDmaReadyTb = 0;
    uint64_t aiDmaPeriodTb = 182250ULL;
    struct DspAsndReply { uint32_t value; uint64_t readyTb; };
    std::deque<DspAsndReply> dspAsndReplies;
    bool dspAsndMode = false;
    bool dspAsndExpectVect = false;
    uint32_t dspAsndVectPhys = 0;
    uint16_t dspAsndReg[32] = {};
    uint16_t dspAsndSamp[16] = {};
    uint16_t dspAsndSnd[2048] = {};
    uint16_t dspAsndReturn = 4;
    uint32_t dspBootSyncCount = 0;
    uint32_t dspInitTokenCount = 0;
    uint32_t dspResumeCount = 0;
    uint32_t dspReplyDeliveredCount = 0;
    uint32_t dspAsndCmdCount = 0;
    uint32_t dspAxResumeCount = 0;
    uint32_t dspMailLogCount = 0;
    uint32_t dspCmdLogCount = 0;
    uint32_t dspStructLogCount = 0;
    uint32_t dspCsrLogCount = 0;
    uint32_t dspReplyLogCount = 0;
    uint32_t dspMixLogCount = 0;
    std::function<void(const int16_t*, uint32_t, uint32_t)> onAiDma; // campioni, conteggio, sample rate AI
    uint32_t ipcPpcMsg = 0;
    uint32_t ipcArmMsg = 0;
    uint32_t ipcCtrl = 0;
    uint32_t ipcProcessedMsg = 0;
    std::deque<uint32_t> pendingIpcReplies;
    uint32_t piIntSr = 0;
    uint32_t piIntMr = 0;
    uint32_t hwIrqFlag = 0;
    uint32_t hwIrqMask = 0;
    uint64_t lastViTbTicks = 0;
    uint64_t decStartTb = 0;
    uint32_t decStartVal = 0xFFFFFFFFu;
    bool     decArmed = false;
    uint32_t pollCounter = 0;
    struct TempThrDiag { uint64_t pumps = 0; uint32_t lastPc = 0; uint32_t switches = 0; };
    std::unordered_map<uint32_t, TempThrDiag> tempThrDiag;
    uint64_t tempThrLastLogTb = 0;
    uint32_t diagLogCount = 0;
    int32_t  diFd = -1;
    struct DelayedIpcReply { uint32_t msgAddr; uint64_t readyTb; };
    std::deque<DelayedIpcReply> delayedIpcReplies;
    uint16_t cpSr = 0x000Cu;
    uint16_t cpCr = 0x0000u;
    uint32_t piCpWrtExact = 0;
    uint8_t  wparBuf[32] = {};
    uint32_t wparCount = 0;
    bool     cpBpArmed = false;
    uint64_t cpBpReadyTb = 0;
    uint32_t aiCtrl = 0;
    uint32_t aiVol = 0;
    // Stato mixer AX persistente tra command list (rampe volume, compressore)
    uint16_t axLastMainVolume = 0x8000;
    uint16_t axLastAuxVolumes[3] = {0x8000, 0x8000, 0x8000};
    uint16_t axCompressorPos = 0;
    // Registri DMA ARAM (0xCC005020..0xCC00502A)
    uint32_t arDmaMm = 0;
    uint32_t arDmaAr = 0;
    uint32_t arDmaCnt = 0;
    bool arDmaDir = false;
    // AIDFR (bit 6 di AI_CONTROL): 0 = 48 kHz, 1 = 32 kHz
    uint32_t AiSampleRate() const { return (aiCtrl & 0x40u) ? 32000u : 48000u; }
    // VI: formato da VI_DCR (FMT bit 8-9: 0 NTSC, 1 PAL, 2 MPAL, 3 Debug)
    uint16_t viDisplayControl = 0;
    uint32_t viRefreshHz = 60;
    uint32_t viBeamLines = 525;
    bool viConfigured = false;
    // Registri timing VI (Hollywood) per aspect/offset di presentazione stile Dolphin:
    // vertical timing (EQU/ACV), horizontal timing 0/1 (HLW/HBS640/HBE640), vblank odd/even (PRB/PSB).
    uint16_t viVertTiming = 0;
    uint32_t viHT0 = 0, viHT1 = 0, viVBlankOdd = 0, viVBlankEven = 0;
    bool ViTimingValid() const {
        return (viHT0 & 0x3FFu) != 0 && (((viVertTiming >> 4) & 0x3FFu) != 0);
    }
    // Aspect del VI secondo la formula di Dolphin (VideoInterface::GetAspectRatio).
    // Ritorna 0 se i registri timing non sono validi.
    float GuestViAspect() const {
        if (!ViTimingValid()) return 0.0f;
        const uint32_t equ = viVertTiming & 0xFu;
        const uint32_t acv = (viVertTiming >> 4) & 0x3FFu;
        const uint32_t hlw = viHT0 & 0x3FFu;
        const int32_t hbe640 = (int32_t)((viHT1 >> 7) & 0x3FFu);
        const int32_t hbs640 = (int32_t)((viHT1 >> 17) & 0x3FFu);
        const int32_t activeW = (int32_t)hlw + hbs640 - hbe640;
        const uint32_t prbEven = viVBlankEven & 0x3FFu;
        const uint32_t psbEven = (viVBlankEven >> 16) & 0x3FFu;
        const uint32_t halfLinesEvenField = 3u * equ + prbEven + 2u * acv + psbEven;
        if (activeW <= 0 || halfLinesEvenField == 0) return 0.0f;
        float hRatio = (float)activeW / (2.0f * (float)hlw);
        float vRatio = (2.0f * (float)acv) / (float)halfLinesEvenField;
        if (viRefreshHz == 50u) { // PAL
            hRatio *= 64.0f / 52.0f;
            vRatio *= 625.0f / 576.0f;
        } else { // NTSC
            hRatio *= 63.555555f / 52.655555f;
            vRatio *= 525.0f / 486.0f;
        }
        float ar = (hRatio / vRatio) * (4.0f / 3.0f);
        return (ar >= 1.0f && ar <= 2.6f) ? ar : 0.0f;
    }
    // Interlacciato solo se VI_DCR e' stato scritto e NIN (bit2) e' 0
    bool ViInterlaced() const { return viConfigured && (viDisplayControl & 0x0004u) == 0; }
    // Indirizzamento campi VI: TFBL/BFBL decodificati separatamente. Attenzione: TFBL != BFBL
    // non significa "due campi": molti titoli riscrivono solo TFBL come doppio buffer e BFBL
    // resta all'indirizzo precedente, pur contenendo ogni buffer un frame intero. Il presenter
    // quindi presenta di default il buffer corrente INTERO (WII_FIELDS=separate attiva la
    // vecchia presentazione a meta' frame, che dimezza la risoluzione verticale).
    uint32_t viTopFb = 0, viBottomFb = 0;
    bool viNextFieldTop = true;
    bool viCurrentFieldTop = true;
    std::atomic<uint64_t> viFieldSeq{0};
    bool FieldSeparated() const { return viTopFb != 0 && viBottomFb != 0 && viTopFb != viBottomFb; }
    uint32_t CurrentFieldAddress() const { return viCurrentFieldTop ? viTopFb : viBottomFb; }
    const uint8_t* GetFieldHost() const {
        uint32_t a = CurrentFieldAddress();
        return a ? GuestToHost(a, XfbBytes()) : nullptr;
    }
    uint32_t aiSampleCnt = 0;
    uint32_t aiItTarget = 0;
    SiPadInput siPadInput[4]{};
    uint32_t siOutBuf[4]{};
    uint32_t siInBufH[4]{};
    uint32_t siInBufL[4]{};
    uint32_t siPoll = 0;
    uint32_t siComCsr = 0;
    uint32_t siSr = 0;
    uint32_t siExiLk = 0;
    uint8_t  siBuf[128]{};
    bool     siRumble[4]{};
    uint32_t mmioStore[0x8000] = {};
    uint32_t wgPiBas = 0;
    uint32_t wgPiTop = 0;
    bool     wgIsWparRedirect = false;
    bool     wgRedirected = false;

    inline void RefreshWgPipeMode() {
        wgPiBas = mmioStore[0x300Cu >> 1] & 0x1FFFFFFFu;
        wgPiTop = mmioStore[0x3010u >> 1] & 0x1FFFFFFFu;
        uint32_t cpBas = GetCp32(0x20u) & 0x1FFFFFFFu;
        uint32_t cpEnd = GetCp32(0x24u) & 0x1FFFFFFFu;
        wgIsWparRedirect = (wgPiBas == 0u && wgPiTop == 0x04000000u);
        wgRedirected = (wgPiTop > wgPiBas && (wgPiBas != cpBas || wgPiTop != cpEnd));
    }

    inline uint32_t GetCp32(uint32_t offLo) const {
        return ((mmioStore[(offLo + 2u) >> 1] & 0xFFFFu) << 16) | (mmioStore[offLo >> 1] & 0xFFFFu);
    }
    inline void SetCp32(uint32_t offLo, uint32_t val) {
        mmioStore[offLo >> 1] = val & 0xFFFFu;
        mmioStore[(offLo + 2u) >> 1] = (val >> 16) & 0xFFFFu;
    }

    inline uint32_t ComputePiIntSr() const {
        uint32_t sr = piIntSr;
        if ((hwIrqFlag & hwIrqMask) != 0) sr |= 0x00004000u;
        if (gx.peStatus & 0x0004u) sr |= 0x00000200u; // PE_TOKEN
        if (gx.peStatus & 0x0008u) sr |= 0x00000400u; // PE_FINISH
        if ((cpSr & 0x0010u) && (cpCr & 0x0020u)) sr |= 0x00000800u; // PI_CP (BPINT)
        if (((siComCsr & 0xC0000000u) == 0xC0000000u) || ((siComCsr & 0x18000000u) == 0x18000000u)) {
            sr |= 0x00000008u; // PI_SI (TCINT | RDSTINT masked)
        }
        if (HwIrqEnabled() && ((((dspCsr >> 1) & dspCsr) & 0x00A8u) != 0u)) sr |= 0x00000040u; // PI_DSP (AI/DSP/AR interrupt & mask)
        return sr;
    }

    // Supporto multi-threading OSThread cooperativo tramite Win32 Fibers
    struct GuestFiber {
        LPVOID handle = nullptr;
        uint32_t startPc = 0;
        bool parkedInIdle = false;
        uint32_t resumePc = 0;
        bool hasSavedFpu = false;
        PairedSingle fpr[32]{};
        uint32_t fpscr = 0;
        bool suspendedInIrq = false; // tuxedo: fiber sospeso dentro un dispatch IRQ (stack host integro)
    };
    void SaveFiberFpu(uint32_t tid, const PPCContext* c) {
        if (tid == 0 || !c) return;
        auto& f = fibers[tid];
        std::memcpy(f.fpr, c->f, sizeof(f.fpr));
        f.fpscr = c->fpscr;
        f.hasSavedFpu = true;
    }
    void RestoreFiberFpu(uint32_t tid, PPCContext* c) {
        if (tid == 0 || !c) return;
        auto it = fibers.find(tid);
        if (it != fibers.end() && it->second.hasSavedFpu) {
            std::memcpy(c->f, it->second.fpr, sizeof(c->f));
            c->fpscr = it->second.fpscr;
        }
    }
    LPVOID bootFiber = nullptr;
    LPVOID idleFiber = nullptr;
    std::jmp_buf bootFiberJmp;
    std::unordered_map<LPVOID, std::jmp_buf*> fiberJmpBufs;
    uint32_t activeGuestThread = 0;
    // true quando un DOL e' stato caricato: gli IRQ hardware (VI retrace, decrementer,
    // IPC) vanno consegnati anche senza disco, altrimenti VIDEO_WaitVSync non ritorna mai.
    bool guestLoaded = false;
    uint32_t spinLoopCounter = 0;
    uint64_t lastSpinPumpTb = 0;
    uint32_t pendingFiberStartPc = 0;
    bool deliveringIrq = false;
    uint32_t deliveringIrqPc = 0; // tuxedo: PC salvato in srr0 all'ingresso della prelazione IRQ
    bool rfiUnwind = false;
    bool inSystemCall = false;
    uint32_t syscallReturnPc = 0;
    bool wokeFromIdle = false;
    uint32_t wokeResumePc = 0;
    uint32_t idleResumePc = 0;
    std::unordered_map<uint32_t, GuestFiber> fibers;
    std::unordered_map<uint32_t, LPVOID> switchedContexts;
    uint32_t activeSwitchedContext = 0;

    // Watchpoint diagnostico (temporaneo): intercetta scritture su indirizzi guest.
    static constexpr int kMaxWatchAddrs = 32;
    uint32_t watchAddrs[kMaxWatchAddrs] = {};
    int watchAddrCount = 0;
    bool watchActive = false;
    int watchLogBudget = 0;
    void AddWatch(uint32_t addr) {
        if (watchAddrCount < kMaxWatchAddrs) {
            watchAddrs[watchAddrCount++] = addr & ~3u;
            watchActive = true;
            watchLogBudget = 200;
        }
    }
    void WatchWrite(uint32_t addr, uint32_t val, int width);

    void SwitchGuestContext(PPCContext* ctx);
    inline void ResumeCurrentFiberFromGuestContext();
    inline void RunResumedFiberLoop(PPCContext* ctx);

    void EnsureBootFiber() {
        if (!bootFiber) {
            bootFiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);
        }
    }
    void EnsureIdleFiber();
    inline bool ConsumeWokeFromIdle(PPCContext* ctx);
    inline bool ShouldUnwindRfi(PPCContext* ctx);

    // I DOL puri non hanno un disco aperto, ma il timer/VI devono comunque generare IRQ.
    bool HwIrqEnabled() const { return disc.isOpen || guestLoaded; }

    void ResetSi() {
        std::memset(siOutBuf, 0, sizeof(siOutBuf));
        std::memset(siInBufH, 0, sizeof(siInBufH));
        std::memset(siInBufL, 0, sizeof(siInBufL));
        siPoll = 0;
        siComCsr = 0;
        siSr = 0;
        siExiLk = 0;
        std::memset(siBuf, 0, sizeof(siBuf));
        std::memset(siRumble, 0, sizeof(siRumble));
        for (auto& pad : siPadInput) pad = SiPadInput{};
        siPadInput[0].connected = true;
    }

    void ResetDspOperationalState(bool clearCounters) {
        dspDmaDone = false;
        dspMailReady = false;
        dspOutMails.clear();
        dspInHi = 0;
        dspBootExpectVec = false;
        dspTaskBooted = false;
        dspIromBootPending = false;
        dspAxCmdListNext = false;
        dspInitMailArmed = false;
        dspInitReadyTb = 0;
        dspResumeArmed = false;
        dspResumeReadyTb = 0;
        dspAsndReplies.clear();
        dspAsndMode = false;
        dspAsndExpectVect = false;
        dspAsndVectPhys = 0;
        std::memset(dspAsndReg, 0, sizeof(dspAsndReg));
        std::memset(dspAsndSamp, 0, sizeof(dspAsndSamp));
        std::memset(dspAsndSnd, 0, sizeof(dspAsndSnd));
        dspAsndReturn = 4;
        if (clearCounters) {
            dspBootSyncCount = 0;
            dspInitTokenCount = 0;
            dspResumeCount = 0;
            dspReplyDeliveredCount = 0;
            dspAsndCmdCount = 0;
            dspAxResumeCount = 0;
            dspMailLogCount = 0;
            dspCmdLogCount = 0;
            dspStructLogCount = 0;
            dspCsrLogCount = 0;
            dspReplyLogCount = 0;
            dspMixLogCount = 0;
        }
    }

    void Reset() {
        std::memset(mmioStore, 0, sizeof(mmioStore));
        currentFramebufferAddress = 0;
        frameReady = false;
        xfbSeq = 0;
        wpadButtons.store(0, std::memory_order_relaxed);
        guestExitRequested.store(false, std::memory_order_relaxed);
        xfbWidth = 640;
        xfbHeight = 480;
        xfbChangeLogCount = 0;
        // ARINT is raised when a DMA completes, never at reset.
        dspCsr = disc.isOpen ? 0x0004u : 0u;
        ResetDspOperationalState(true);
        aiDmaArmed = false;
        aiDmaStartTb = 0;
        aiDmaReadyTb = 0;
        aiDmaPeriodTb = 182250ULL;
        ipcPpcMsg = 0;
        ipcArmMsg = 0;
        ipcCtrl = 0u;
        ipcProcessedMsg = 0;
        pendingIpcReplies.clear();
        delayedIpcReplies.clear();
        cpSr = 0x000Cu;
        cpCr = 0x0000u;
        piCpWrtExact = 0;
        std::memset(wparBuf, 0, sizeof(wparBuf));
        wparCount = 0;
        wgPiBas = 0;
        wgPiTop = 0;
        wgIsWparRedirect = false;
        wgRedirected = false;
        cpBpArmed = false;
        cpBpReadyTb = 0;
        aiCtrl = 0;
        aiVol = 0;
        viDisplayControl = 0;
        viRefreshHz = 60;
        viBeamLines = 525;
        viVertTiming = 0;
        viHT0 = viHT1 = viVBlankOdd = viVBlankEven = 0;
        viConfigured = false;
        viTopFb = viBottomFb = 0;
        viNextFieldTop = true;
        viCurrentFieldTop = true;
        viFieldSeq.store(0, std::memory_order_relaxed);
        axLastMainVolume = 0x8000;
        axLastAuxVolumes[0] = axLastAuxVolumes[1] = axLastAuxVolumes[2] = 0x8000;
        axCompressorPos = 0;
        arDmaMm = arDmaAr = arDmaCnt = 0;
        arDmaDir = false;
        aiSampleCnt = 0;
        aiItTarget = 0;
        piIntSr = 0;
        piIntMr = 0;
        hwIrqFlag = 0;
        // Su Hollywood PPCIRQMASK parte con il bit IPC_BROADWAY (bit 30) abilitato
        // (Dolphin WiiIPC::InitState: m_ppc_irq_masks |= INT_CAUSE_IPC_BROADWAY).
        hwIrqMask = 0x40000000u;
        lastViTbTicks = GetTimeBaseTicks();
        viBeamEpochTb = 0;
        decStartTb = 0;
        decStartVal = 0xFFFFFFFFu;
        decArmed = false;
        pollCounter = 0;
        activeGuestThread = 0;
        deliveringIrq = false;
        deliveringIrqPc = 0;
        rfiUnwind = false;
        inSystemCall = false;
        syscallReturnPc = 0;
        wokeFromIdle = false;
        wokeResumePc = 0;
        idleResumePc = 0;
        pendingFiberStartPc = 0;
        fiberJmpBufs.clear();
        fibers.clear();
        for (const auto& entry : switchedContexts) {
            if (entry.second != bootFiber && (!IsThreadAFiber() || entry.second != GetCurrentFiber())) DeleteFiber(entry.second);
        }
        switchedContexts.clear();
        activeSwitchedContext = 0;
        watchAddrCount = 0;
        watchActive = false;
        watchLogBudget = 0;
        ResetSi();
        gx.ResetState();
        jit.Reset();
    }

    NativeWiiRuntime() {
        mem1 = (uint8_t*)malloc(MEM1_SIZE);
        mem2 = (uint8_t*)malloc(MEM2_SIZE);
        dispatchTable = (void(**)(PPCContext*))calloc(MEM1_SIZE / 4, sizeof(void*));
        std::memset(mem1, 0, MEM1_SIZE);
        std::memset(mem2, 0, MEM2_SIZE);
        gx.BindMemory(mem1, MEM1_SIZE, mem2, MEM2_SIZE, [this](uint32_t xfbAddr, const char* src) {
            this->SetXfbAddress(xfbAddr, src);
        });
        gx.onDebugLog = [](const char* msg) {
            if (msg) Log(msg);
        };
        Reset();
    }

    ~NativeWiiRuntime() {
        free(mem1);
        free(mem2);
        free(dispatchTable);
    }

    void RegisterFunction(uint32_t ppcAddr, void (*nativeFunc)(PPCContext*)) {
        uint8_t top = (ppcAddr >> 24) & 0xF8;
        if (top == 0x80 || top == 0x00 || top == 0xC0 || top == 0xE0) {
            uint32_t idx = (ppcAddr & (MEM1_SIZE - 1)) >> 2;
            if (idx < (MEM1_SIZE / 4)) {
                if (dispatchTable[idx] == nullptr) ++registeredFunctionCount;
                dispatchTable[idx] = nativeFunc;
            }
        }
    }

    // True se ppcAddr e' l'inizio di una funzione ricompilata registrata.
    bool IsRegisteredFunction(uint32_t ppcAddr) {
        uint8_t top = (ppcAddr >> 24) & 0xF8;
        if (top != 0x80 && top != 0x00 && top != 0xC0 && top != 0xE0) return false;
        uint32_t idx = (ppcAddr & (MEM1_SIZE - 1)) >> 2;
        return dispatchTable != nullptr && idx < (MEM1_SIZE / 4) && dispatchTable[idx] != nullptr;
    }

    bool LoadDol(const std::string& filePath, DolExecutable* outDol = nullptr) {
        DolExecutable dol;
        std::vector<std::string> searchPaths = { filePath };
        Log("[RUNTIME] LoadDol: ricerca gioco (path esplicito='" + filePath + "')");
        {
            std::ifstream gp("game_path.txt");
            std::string savedPath;
            if (gp.is_open() && std::getline(gp, savedPath) && !savedPath.empty()) {
                Log("[RUNTIME] game_path.txt -> " + savedPath);
                searchPaths.push_back(savedPath);
            } else {
                Log("[RUNTIME] game_path.txt assente o vuoto");
            }
        }
        searchPaths.push_back("boot.dol");
        searchPaths.push_back("./boot.dol");
        searchPaths.push_back("../boot.dol");
        searchPaths.push_back("../../boot.dol");
        searchPaths.push_back("C:/Users/Valerio/Desktop/wiirecomp/boot.dol");

        disc.Close();
        ios.AttachDisc(nullptr);
        bool loaded = false;
        for (const auto& p : searchPaths) {
            if (p.empty()) continue;
            Log("[RUNTIME] Provo percorso gioco: " + p);
            if (DiscImageReader::IsDiscImage(p)) {
                Log("[RUNTIME] " + p + " e' un'immagine disco WBFS/ISO");
                if (disc.Open(p)) {
                    Log("[RUNTIME] Estrazione main.dol da " + p + "...");
                    std::vector<uint8_t> dolBytes;
                    if (disc.ExtractMainDol(dolBytes) && dol.LoadFromMemory(dolBytes.data(), dolBytes.size(), p)) {
                        ios.AttachDisc(&disc);
                        loaded = true;
                        Log("[RUNTIME] Gioco caricato dall'immagine disco: " + p);
                        break;
                    }
                    Log("[RUNTIME] Estrazione DOL fallita da " + p);
                    disc.Close();
                } else {
                    Log("[RUNTIME] Apertura immagine disco fallita: " + p);
                }
            } else if (dol.Load(p)) {
                loaded = true;
                Log("[RUNTIME] Gioco caricato da file: " + p);
                break;
            } else {
                Log("[RUNTIME] Percorso non utilizzabile: " + p);
            }
        }
        if (!loaded) {
            Log(std::string("[RUNTIME] Impossibile caricare il file DOL/WBFS: ") + filePath);
            return false;
        }
        if (outDol) *outDol = dol;
        return FinishLoadDol(dol);
    }

    bool LoadDolFromMemory(const uint8_t* data, size_t size, const std::string& label = "<memory>", DolExecutable* outDol = nullptr) {
        DolExecutable dol;
        Log("[RUNTIME] LoadDolFromMemory: " + label + " (" + std::to_string(size) + " byte)");
        disc.Close();
        ios.AttachDisc(nullptr);
        if (!data || size == 0 || !dol.LoadFromMemory(data, size, label)) {
            Log(std::string("[RUNTIME] Impossibile caricare il file DOL in memoria: ") + label);
            return false;
        }
        if (outDol) *outDol = dol;
        return FinishLoadDol(dol);
    }

    bool FinishLoadDol(const DolExecutable& dol) {
        char buf[256];
        snprintf(buf, sizeof(buf), "[RUNTIME] Caricato %s in memoria... mem1=%p", disc.isOpen ? disc.gameId.c_str() : "DOL", (void*)mem1);
        Log(buf);
        Log("[RUNTIME] Azzeramento MEM1 (" + std::to_string(MEM1_SIZE / (1024 * 1024)) + " MB) e MEM2 (" + std::to_string(MEM2_SIZE / (1024 * 1024)) + " MB)...");
        std::memset(mem1, 0, MEM1_SIZE);
        std::memset(mem2, 0, MEM2_SIZE);
        Log("[RUNTIME] Reset stato CPU/GPU/audio/IRQ...");
        Reset();
        guestLoaded = true;
        lastSpinPumpTb = GetTimeBaseTicks();

        // Zero BSS prima di copiare le sezioni: nei DOL CodeWarrior bss spanna anche .sdata/.sdata2!
        if (dol.bssAddress && dol.bssSize) {
            uint8_t top = (dol.bssAddress >> 24) & 0xF8;
            if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
                uint32_t offset = dol.bssAddress & (MEM1_SIZE - 1);
                if (offset + dol.bssSize <= MEM1_SIZE) {
                    std::memset(mem1 + offset, 0, dol.bssSize);
                    snprintf(buf, sizeof(buf), "[RUNTIME] BSS azzerata @ 0x%08X (size: %u)", dol.bssAddress, dol.bssSize);
                    Log(buf);
                } else {
                    snprintf(buf, sizeof(buf), "[RUNTIME] BSS fuori MEM1, scartata @ 0x%08X (size: %u)", dol.bssAddress, dol.bssSize);
                    Log(buf);
                }
            } else {
                snprintf(buf, sizeof(buf), "[RUNTIME] BSS fuori regione gestita, scartata @ 0x%08X (size: %u)", dol.bssAddress, dol.bssSize);
                Log(buf);
            }
        } else {
            Log("[RUNTIME] Nessuna BSS da azzerare");
        }

        Log("[RUNTIME] Copia sezioni DOL in memoria: " + std::to_string(dol.sections.size()) + " sezioni");
        for (const auto& sec : dol.sections) {
            snprintf(buf, sizeof(buf), "[RUNTIME] Copia sezione @ 0x%08X (size: %u)", sec.address, sec.size);
            Log(buf);
            uint8_t top = (sec.address >> 24) & 0xF8;
            if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
                uint32_t offset = sec.address & (MEM1_SIZE - 1);
                if (offset + sec.size <= MEM1_SIZE) {
                    std::memcpy(mem1 + offset, sec.data.data(), sec.size);
                    Log("  -> copiata in MEM1 @ offset 0x" + HexStr(offset));
                } else {
                    Log("  -> SCARTATA: fuori MEM1");
                }
            } else if (((sec.address >> 24) & 0xFC) == 0x90 || ((sec.address >> 24) & 0xFC) == 0xD0 || ((sec.address >> 24) & 0xFC) == 0x10) {
                uint32_t offset = sec.address & (MEM2_SIZE - 1);
                if (offset + sec.size <= MEM2_SIZE) {
                    std::memcpy(mem2 + offset, sec.data.data(), sec.size);
                    Log("  -> copiata in MEM2 @ offset 0x" + HexStr(offset));
                } else {
                    Log("  -> SCARTATA: fuori MEM2");
                }
            } else {
                Log("  -> SCARTATA: regione indirizzi non gestita");
            }
        }

        arenaLo = dol.bssAddress + dol.bssSize;
        if (arenaLo == 0) arenaLo = 0x80130000;
        arenaLo = (arenaLo + 0x1F) & ~0x1Fu;
        Log("[RUNTIME] Calcolo arenaLo: " + HexStr(arenaLo));

        auto OverlapsDol = [&](uint32_t addr, uint32_t size) {
            for (const auto& s : dol.sections) {
                if (s.size == 0) continue;
                if (addr < s.address + s.size && addr + size > s.address) return true;
            }
            return false;
        };

        if (disc.isOpen && disc.isWiiDisc) {
            Log("[RUNTIME] Setup low-memory Wii retail (MEM1 24 MB + MEM2 64 MB + IOS)");
            // Layout fedele Apploader/BS2 Wii (24 MB MEM1 + BI2 + FST + MEM2 64 MB)
            if (disc.bootAndBi2.size() >= 0x440) {
                std::memcpy(mem1, disc.bootAndBi2.data(), 0x40);
                Log("[RUNTIME] Low-memory: copiati 0x40 byte boot header");
            }
            uint32_t bi2Addr = 0x817FE000u;
            if (disc.bootAndBi2.size() >= 0x2440) {
                std::memcpy(mem1 + (bi2Addr & 0x01FFFFFFu), disc.bootAndBi2.data() + 0x440, 0x2000);
                Write32(0x800000F4u, bi2Addr);
                Log("[RUNTIME] Low-memory: copiato bi2 @ " + HexStr(bi2Addr));
            }
            uint32_t fstBase = bi2Addr;
            if (!disc.fstData.empty() && disc.fstData.size() < 0x400000u) {
                fstBase = (bi2Addr - (uint32_t)disc.fstData.size()) & ~0x1Fu;
                std::memcpy(mem1 + (fstBase & 0x01FFFFFFu), disc.fstData.data(), disc.fstData.size());
                Write32(0x80000038u, fstBase);
                Write32(0x8000003Cu, (uint32_t)disc.fstData.size());
                Log("[RUNTIME] Low-memory: FST copiato @ " + HexStr(fstBase) + " (" + std::to_string(disc.fstData.size()) + " byte)");
            } else {
                Write32(0x80000038u, 0);
                Log("[RUNTIME] Low-memory: FST assente");
            }
            Write32(0x80000020u, 0x0D15EA5Eu);
            Write32(0x80000024u, 0x00000001u);
            Write32(0x80000028u, 0x01800000u);      // 24 MB MEM1
            Write32(0x8000002Cu, 0x00000023u);      // Wii retail board
            Write32(0x80000030u, 0x00000000u);
            Write32(0x80000034u, fstBase);          // MEM1 ArenaHi = fondo FST
            Write32(0x800000CCu, (disc.regionByte == 2) ? 1u : 0u); // PAL vs NTSC
            Write32(0x800000E4u, 0);
            Write32(0x800000ECu, fstBase);
            Write32(0x800000F0u, 0x01800000u);
            Write32(0x800000F8u, 0x0E7BE2C0u);      // Bus Clock 243 MHz
            Write32(0x800000FCu, 0x2B73A840u);      // CPU Clock 729 MHz
            Log("[RUNTIME] Low-memory: globals OS 0x80000020..0x800000FC scritti");

            if (!OverlapsDol(0x80003100u, 0x94u)) {
                Write32(0x800030E4u, 0x00000002u);
                Write32(0x800030E8u, 0x00000002u);
                Write32(0x80003100u, 0x01800000u);  // MEM1 phys 24 MB
                Write32(0x80003104u, 0x01800000u);  // MEM1 sim
                Write32(0x80003108u, 0x81800000u);  // MEM1 end
                Write32(0x8000310Cu, arenaLo + 0x10000u);
                Write32(0x80003110u, fstBase);      // MEM1 ArenaHi
                Write32(0x80003118u, 0x04000000u);  // MEM2 phys 64 MB
                Write32(0x8000311Cu, 0x04000000u);  // MEM2 sim
                Write32(0x80003120u, 0x90000000u);  // MEM2 usable start
                Write32(0x80003124u, 0x90000800u);  // MEM2 ArenaLo
                Write32(0x80003128u, 0x933E0000u);  // MEM2 ArenaHi
                Write32(0x8000312Cu, 0x935E0000u);  // MEM2 usable end
                Write32(0x80003130u, 0x933E0000u);  // IPCBufferLo
                Write32(0x80003134u, 0x93400000u);  // IPCBufferHi (128 KB IPC buffer)
                Write32(0x80003138u, 0x00000011u);  // Hollywood board flags
                Write32(0x80003140u, 0x00381600u);  // IOS56
                Write32(0x80003144u, 0x00091124u);
                Write32(0x8000315Cu, 0x80800000u);
                if (disc.gameId.size() >= 4) {
                    std::memcpy(mem1 + 0x3180u, disc.gameId.data(), 4);
                }
                Write32(0x80003184u, 0x00000080u);
                Write32(0x80003188u, 0x00381600u);
                Log("[RUNTIME] Low-memory: struct OS 0x80003100..0x80003188 scritta");
            } else {
                Log("[RUNTIME] Low-memory: struct OS 0x80003100 sovrapposta al DOL, salto");
            }
        } else {
            Log("[RUNTIME] Setup low-memory homebrew/libogc");
            // Setup Low Memory OS Globals per homebrew libogc
            Write32(0x80000020, 0x0D15EA5Eu);
            Write32(0x80000024, 0x00000001u);
            Write32(0x80000028, (uint32_t)MEM1_SIZE);
            Write32(0x8000002C, 0x00000002u);
            Write32(0x80000030, (uint32_t)MEM1_SIZE);
            Write32(0x80000034, arenaLo);
            Write32(0x80000038, 0x80000000 + (uint32_t)MEM1_SIZE - 0x1000);
            Write32(0x800000CC, 0);
            Write32(0x800000E4, 0);
            Write32(0x800000F0, (uint32_t)MEM1_SIZE);
            Write32(0x800000F8, 0x0E7BE2C0u);
            Write32(0x800000FC, 0x2B73A840u);
            Log("[RUNTIME] Low-memory: globals OS scritti");

            if (!OverlapsDol(0x80003100, 0x40)) {
                Write32(0x80003100, 0x01800000u);
                Write32(0x80003104, 0x01800000u);
                Write32(0x80003108, 0x01800000u);
                Write32(0x80003118, 0x04000000u);
                Write32(0x8000311C, 0x04000000u);
                Write32(0x80003120, 0x90000000u);  // MEM2 usable start
                Write32(0x80003124, 0x90000800u);  // MEM2 ArenaLo (deve essere < ArenaHi)
                Write32(0x80003128, 0x933E0000u);  // MEM2 ArenaHi
                Write32(0x8000312C, 0x935E0000u);  // MEM2 usable end
                Write32(0x80003130, 0x933E0000u);  // IPCBufferLo
                Write32(0x80003134, 0x93400000u);  // IPCBufferHi (128 KB IPC buffer)
                Log("[RUNTIME] Low-memory: struct OS 0x80003100 scritta");
            } else {
                Log("[RUNTIME] Low-memory: struct OS 0x80003100 sovrapposta al DOL, salto");
            }
        }

        entryPoint = dol.entryPoint;
        snprintf(buf, sizeof(buf), "[RUNTIME] Pronto in memoria! EntryPoint: 0x%08X", entryPoint);
        Log(buf);
        return true;
    }

    // ================= XFB: validazione e traduzione indirizzi =================
    // Traduce un indirizzo guest (K0 0x80.., K1 0xC0.., fisico, MEM2 0x90../0xD0../0x10..)
    // in un puntatore host. Ritorna nullptr se l'intervallo [addr, addr+len) non sta nella RAM emulata.
    WII_FORCEINLINE const uint8_t* GuestToHost(uint32_t addr, size_t len) const {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            uint32_t phys = addr - 0x80000000u;
            return (phys + len <= MEM1_SIZE) ? mem1 + phys : nullptr;
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            uint32_t off = addr - 0x90000000u;
            return (off + len <= MEM2_SIZE) ? mem2 + off : nullptr;
        }
        return GuestToHostSlow(addr, len);
    }

    WII_NOINLINE const uint8_t* GuestToHostSlow(uint32_t addr, size_t len) const {
        uint8_t top1 = (addr >> 24) & 0xF8;
        if (top1 == 0x00 || top1 == 0x80 || top1 == 0xC0 || top1 == 0xE0) {
            uint32_t phys = addr & (MEM1_SIZE - 1);
            return (phys + len <= MEM1_SIZE) ? mem1 + phys : nullptr;
        }
        uint8_t top2 = (addr >> 24) & 0xFC;
        if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
            uint32_t off = addr & (MEM2_SIZE - 1);
            return (off + len <= MEM2_SIZE) ? mem2 + off : nullptr;
        }
        return nullptr;
    }

    // Host pointer dell'XFB corrente, oppure nullptr se non ce n'e' uno valido
    const uint8_t* GetXfbHost() const {
        if (currentFramebufferAddress == 0) return nullptr;
        return GuestToHost(currentFramebufferAddress, XfbBytes());
    }

    // Registra un nuovo XFB solo se e' plausibile (allineato a 32 byte e interamente dentro la RAM).
    // Supporta MEM1 e MEM2, double buffering via registro VI, VIDEO_SetNextFramebuffer e GX_CopyDisp.
    bool SetXfbAddress(uint32_t guestAddr, const char* source) {
        if (guestAddr == 0) return false;
        const bool isViReg = (std::strcmp(source, "registro VI") == 0);
        const bool isSetNext = (std::strcmp(source, "VIDEO_SetNextFramebuffer") == 0);
        const bool lowMem = ((guestAddr & 0x1FFFFFFFu) < 0x10000u);
        const uint32_t alignMask = isSetNext ? 0x07u : 0x1Fu;
        if (lowMem || (guestAddr & alignMask) != 0 || GuestToHost(guestAddr, XfbBytes()) == nullptr) {
            if (!isViReg && xfbChangeLogCount < 16) {
                ++xfbChangeLogCount;
                LogConsole(std::string("[VI] XFB scartato (") + source + "): indirizzo non valido " + HexStr(guestAddr));
            }
            return false;
        }
        uint8_t top2 = (guestAddr >> 24) & 0xFC;
        uint32_t norm = (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10)
            ? (0x90000000u | (guestAddr & (MEM2_SIZE - 1)))
            : (guestAddr & (MEM1_SIZE - 1));
        if (norm != currentFramebufferAddress) {
            currentFramebufferAddress = norm;
            if (xfbChangeLogCount < 16) {
                ++xfbChangeLogCount;
                LogConsole(std::string("[VI] XFB (") + source + ") = " + HexStr(guestAddr) + " (norm " + HexStr(norm) + ")");
            }
        }
        frameReady = true;
        xfbSeq.fetch_add(1, std::memory_order_release);
        return true;
    }

    WII_NOINLINE void MaybeBootstrapBootFiber(uint32_t val) {
        if (val != 0 && fibers.empty() && GetCurrentFiber() != idleFiber) {
            EnsureBootFiber();
            activeGuestThread = val;
            fibers[val] = GuestFiber{ bootFiber, 0, false, 0 };
        }
    }

    // ================= MEMORY ACCESS PRIMITIVES =================
    WII_NOINLINE uint32_t Read32Slow(uint32_t addr);
    WII_NOINLINE void     Write32Slow(uint32_t addr, uint32_t val);
    WII_NOINLINE uint16_t Read16Slow(uint32_t addr);
    WII_NOINLINE void     Write16Slow(uint32_t addr, uint16_t val);
    WII_NOINLINE uint8_t  Read8Slow(uint32_t addr);
    WII_NOINLINE void     Write8Slow(uint32_t addr, uint8_t val);

    WII_FORCEINLINE uint32_t Read32(uint32_t addr) {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            return WII_BYTESWAP32(*reinterpret_cast<uint32_t*>(mem1 + (addr - 0x80000000u)));
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            return WII_BYTESWAP32(*reinterpret_cast<uint32_t*>(mem2 + (addr - 0x90000000u)));
        }
        return Read32Slow(addr);
    }

    // libogc devkitPro 3.x (tuxedo): il vettore IRQ a 0x80000500 e' la copia di
    // PPCExcptEntryGeneral e inizia con "mtsprg0 r11; mtsprg1 r12".
    bool IsTuxedoKernel() {
        return Read32(0x80000500u) == 0x7D7043A6u && Read32(0x80000504u) == 0x7D9143A6u;
    }

    WII_FORCEINLINE void Write32(uint32_t addr, uint32_t val) {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            if (watchActive) WatchWrite(addr, val, 4);
            uint32_t offset = addr - 0x80000000u;
            if (offset == 0x000000E4u) MaybeBootstrapBootFiber(val);
            *reinterpret_cast<uint32_t*>(mem1 + offset) = WII_BYTESWAP32(val);
            jit.InvalidateMem1OffsetFast(offset);
            return;
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            if (watchActive) WatchWrite(addr, val, 4);
            uint32_t offset = addr - 0x90000000u;
            *reinterpret_cast<uint32_t*>(mem2 + offset) = WII_BYTESWAP32(val);
            jit.InvalidateMem2OffsetFast(offset);
            return;
        }
        Write32Slow(addr, val);
    }

    WII_FORCEINLINE uint16_t Read16(uint32_t addr) {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            return WII_BYTESWAP16(*reinterpret_cast<uint16_t*>(mem1 + (addr - 0x80000000u)));
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            return WII_BYTESWAP16(*reinterpret_cast<uint16_t*>(mem2 + (addr - 0x90000000u)));
        }
        return Read16Slow(addr);
    }

    WII_FORCEINLINE void Write16(uint32_t addr, uint16_t val) {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            if (watchActive) WatchWrite(addr, val, 2);
            uint32_t offset = addr - 0x80000000u;
            *reinterpret_cast<uint16_t*>(mem1 + offset) = WII_BYTESWAP16(val);
            jit.InvalidateMem1OffsetFast(offset);
            return;
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            if (watchActive) WatchWrite(addr, val, 2);
            uint32_t offset = addr - 0x90000000u;
            *reinterpret_cast<uint16_t*>(mem2 + offset) = WII_BYTESWAP16(val);
            jit.InvalidateMem2OffsetFast(offset);
            return;
        }
        Write16Slow(addr, val);
    }

    WII_FORCEINLINE uint8_t Read8(uint32_t addr) {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            return mem1[addr - 0x80000000u];
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            return mem2[addr - 0x90000000u];
        }
        return Read8Slow(addr);
    }

    WII_FORCEINLINE void Write8(uint32_t addr, uint8_t val) {
        if ((addr - 0x80000000u) < MEM1_SIZE) {
            if (watchActive) WatchWrite(addr, val, 1);
            uint32_t offset = addr - 0x80000000u;
            mem1[offset] = val;
            jit.InvalidateMem1OffsetFast(offset);
            return;
        }
        if ((addr - 0x90000000u) < MEM2_SIZE) {
            if (watchActive) WatchWrite(addr, val, 1);
            uint32_t offset = addr - 0x90000000u;
            mem2[offset] = val;
            jit.InvalidateMem2OffsetFast(offset);
            return;
        }
        Write8Slow(addr, val);
    }

    inline void UpdateSiRdstInt() {
        if (siSr & 0x20202020u) siComCsr |= 0x10000000u;
        else                    siComCsr &= ~0x10000000u;
    }

    inline void PackSiPadPoll(uint32_t ch, uint8_t out[8]) const {
        const SiPadInput& pad = siPadInput[ch];
        out[0] = (uint8_t)((pad.buttons >> 8) & 0x1Fu);
        out[1] = (uint8_t)((pad.buttons & 0x7Fu) | 0x80u); // USE_ORIGIN bit 0x00800000, ERRSTAT=0
        out[2] = pad.stickX;
        out[3] = pad.stickY;
        out[4] = pad.substickX;
        out[5] = pad.substickY;
        out[6] = pad.trigL;
        out[7] = pad.trigR;
    }

    inline void PollSiChannel(uint32_t ch) {
        if (ch >= 4u) return;
        const uint32_t shift = (3u - ch) * 8u;
        if (!siPadInput[ch].connected) {
            siSr &= ~(0x20u << shift);
            siSr |= (0x08u << shift);
            siInBufH[ch] = 0x80000000u; // ERRSTAT
            siInBufL[ch] = 0u;
            siRumble[ch] = false;
            return;
        }
        const uint32_t cmd = (siOutBuf[ch] >> 16) & 0xFFu;
        if (cmd == 0x40u || (siOutBuf[ch] >> 16) == 0u) {
            siRumble[ch] = ((siOutBuf[ch] & 0x03u) == 1u);
        }
        uint8_t r[8]{};
        PackSiPadPoll(ch, r);
        siInBufH[ch] = ((uint32_t)r[0] << 24) | ((uint32_t)r[1] << 16) |
                       ((uint32_t)r[2] << 8)  | (uint32_t)r[3];
        siInBufL[ch] = ((uint32_t)r[4] << 24) | ((uint32_t)r[5] << 16) |
                       ((uint32_t)r[6] << 8)  | (uint32_t)r[7];
        siSr &= ~(0x08u << shift);
        siSr |= (0x20u << shift);
    }

    inline void PumpSiPoll() {
        for (uint32_t ch = 0; ch < 4u; ++ch) {
            if (siPoll & (0x80u >> ch)) {
                PollSiChannel(ch);
            }
        }
        UpdateSiRdstInt();
    }

    WII_NOINLINE uint32_t HandleSiRead(uint32_t addr, uint8_t width = 4u) {
        const uint32_t off = addr & 0xFFu;
        if (off >= 0x80u) {
            const uint32_t idx = off - 0x80u;
            if (width == 1u) return siBuf[idx];
            if (width == 2u) {
                const uint32_t b0 = siBuf[idx];
                const uint32_t b1 = (idx + 1u < 128u) ? siBuf[idx + 1u] : 0u;
                return (b0 << 8) | b1;
            }
            uint32_t v = 0;
            for (uint32_t i = 0; i < 4u; ++i) {
                const uint8_t b = (idx + i < 128u) ? siBuf[idx + i] : 0u;
                v = (v << 8) | b;
            }
            return v;
        }
        const uint32_t regOff = off & ~3u;
        uint32_t regVal = 0;
        if (regOff < 0x30u) {
            const uint32_t ch = regOff / 12u;
            const uint32_t sub = regOff % 12u;
            if (sub == 0u)      regVal = siOutBuf[ch];
            else if (sub == 4u) regVal = siInBufH[ch];
            else {
                regVal = siInBufL[ch];
                if (width == 4u || (off & 3u) + width >= 4u) {
                    siSr &= ~(0x20u << ((3u - ch) * 8u));
                    UpdateSiRdstInt();
                }
            }
        } else if (regOff == 0x30u) {
            regVal = siPoll;
        } else if (regOff == 0x34u) {
            UpdateSiRdstInt();
            regVal = siComCsr;
        } else if (regOff == 0x38u) {
            regVal = siSr;
        } else if (regOff == 0x3Cu) {
            regVal = siExiLk;
        }
        if (width == 1u) return (regVal >> ((3u - (off & 3u)) * 8u)) & 0xFFu;
        if (width == 2u) return (regVal >> ((2u - (off & 2u)) * 8u)) & 0xFFFFu;
        return regVal;
    }

    WII_NOINLINE void HandleSiWrite(uint32_t addr, uint32_t val, uint8_t width = 4u) {
        const uint32_t off = addr & 0xFFu;
        if (off >= 0x80u) {
            const uint32_t idx = off - 0x80u;
            if (width == 1u) {
                siBuf[idx] = (uint8_t)(val & 0xFFu);
            } else if (width == 2u) {
                siBuf[idx] = (uint8_t)((val >> 8) & 0xFFu);
                if (idx + 1u < 128u) siBuf[idx + 1u] = (uint8_t)(val & 0xFFu);
            } else {
                for (uint32_t i = 0; i < 4u; ++i) {
                    if (idx + i < 128u) siBuf[idx + i] = (uint8_t)((val >> (24u - i * 8u)) & 0xFFu);
                }
            }
            return;
        }
        uint32_t mask = 0xFFFFFFFFu;
        uint32_t shifted = val;
        if (width == 1u) {
            const uint32_t s = (3u - (off & 3u)) * 8u;
            mask = 0xFFu << s;
            shifted = (val & 0xFFu) << s;
        } else if (width == 2u) {
            const uint32_t s = (2u - (off & 2u)) * 8u;
            mask = 0xFFFFu << s;
            shifted = (val & 0xFFFFu) << s;
        }
        const uint32_t regOff = off & ~3u;
        if (regOff < 0x30u) {
            if ((regOff % 12u) == 0u) {
                const uint32_t ch = regOff / 12u;
                siOutBuf[ch] = (siOutBuf[ch] & ~mask) | shifted;
            }
            return;
        }
        if (regOff == 0x30u) {
            siPoll = (siPoll & ~mask) | shifted;
            return;
        }
        if (regOff == 0x3Cu) {
            siExiLk = (siExiLk & ~mask) | shifted;
            return;
        }
        if (regOff == 0x38u) {
            siSr &= ~(shifted & 0x0F0F0F0Fu);
            if (shifted & 0x80000000u) {
                PumpSiPoll();
            }
            return;
        }
        if (regOff == 0x34u) {
            if (shifted & 0x80000000u) siComCsr &= ~0x80000000u; // TCINT W1C
            const uint32_t wmask = 0x487F7F06u & mask;
            siComCsr = (siComCsr & ~wmask) | (shifted & wmask);
            if (shifted & 0x00000001u) {
                const uint32_t ch = (siComCsr >> 1) & 0x03u;
                uint32_t outLen = (siComCsr >> 16) & 0x7Fu;
                uint32_t inLen  = (siComCsr >> 8)  & 0x7Fu;
                if (outLen == 0u) outLen = 128u;
                if (inLen == 0u)  inLen  = 128u;
                siComCsr &= ~0x20000000u; // clear COMERR before transaction
                if (!siPadInput[ch].connected) {
                    siSr |= (0x08u << ((3u - ch) * 8u));
                    siComCsr |= 0x20000000u;
                    siRumble[ch] = false;
                } else {
                    siSr &= ~(0x08u << ((3u - ch) * 8u));
                    const uint8_t cmd = siBuf[0];
                    if (cmd == 0x00u || cmd == 0xFFu) {
                        const uint8_t id[3] = { 0x09u, 0x00u, 0x00u };
                        std::memcpy(siBuf, id, std::min<uint32_t>(inLen, 3u));
                        if (inLen >= 3u) siBuf[3] = 0u; // clean 32-bit BE 0x09000000 read
                    } else if (cmd == 0x40u) {
                        if (outLen >= 3u) siRumble[ch] = ((siBuf[2] & 0x03u) == 1u);
                        uint8_t r[8]{};
                        PackSiPadPoll(ch, r);
                        std::memcpy(siBuf, r, std::min<uint32_t>(inLen, 8u));
                        siInBufH[ch] = ((uint32_t)r[0] << 24) | ((uint32_t)r[1] << 16) |
                                       ((uint32_t)r[2] << 8)  | (uint32_t)r[3];
                        siInBufL[ch] = ((uint32_t)r[4] << 24) | ((uint32_t)r[5] << 16) |
                                       ((uint32_t)r[6] << 8)  | (uint32_t)r[7];
                    } else if (cmd == 0x41u || cmd == 0x42u) {
                        const uint8_t orig[10] = { 0x00u, 0x80u, 128u, 128u, 128u, 128u, 0u, 0u, 2u, 2u };
                        std::memcpy(siBuf, orig, std::min<uint32_t>(inLen, 10u));
                    } else {
                        siSr |= (0x08u << ((3u - ch) * 8u));
                        siComCsr |= 0x20000000u;
                    }
                }
                siComCsr |= 0x80000000u;  // TCINT
                siComCsr &= ~0x00000001u; // clear TSTART
            }
            UpdateSiRdstInt();
        }
    }

    WII_NOINLINE uint32_t HandleMMIO_Read(uint32_t addr, uint8_t width = 4u) {
        // CP Status / Control / Clear Registers
        if (addr == 0xCC000000) return disc.isOpen ? (uint32_t)cpSr : 0x0000000Cu;
        if (addr == 0xCC000002) return disc.isOpen ? (uint32_t)cpCr : 0x0000000Cu;
        if (addr == 0xCC000004) return 0;
        // PE Status / Token (GX_SetDrawSync / GX_DrawDone)
        if (addr == 0xCC00100A) return (uint32_t)(disc.isOpen ? gx.peStatus : (gx.peStatus | 0x000Cu));
        if (addr == 0xCC00100E) return (uint32_t)gx.peToken;
        // VI Vertical Beam Position: deriva dal timebase reale (retrace a viRefreshHz),
        // stabile tra letture ravvicinate. Il poll del guest (es. VIDEO_WaitVSync inlined
        // in cube.dol) attende quindi davvero il frame successivo: guest e presenter
        // restano agganciati allo stesso vsync e il buffer XFB e' quiescente mentre il
        // presenter lo copia (niente tearing da riuso anticipato del buffer).
        if (addr == 0xCC00202C) {
            const uint64_t nowTb = GetTimeBaseTicks();
            const uint64_t period = 60750000ULL / (viRefreshHz ? viRefreshHz : 60u);
            const uint32_t lines = viBeamLines ? viBeamLines : 525u;
            const uint64_t perLine = (period / lines) ? (period / lines) : 1;
            if (viBeamEpochTb == 0 || nowTb < viBeamEpochTb) viBeamEpochTb = nowTb;
            beamPos = 1u + (uint32_t)(((nowTb - viBeamEpochTb) / perLine) % lines);
            return beamPos;
        }
        if (addr == 0xCC00202E) {
            return 1u;
        }
        if (addr == 0xCC002002) return mmioStore[0x2002 >> 1] ? (mmioStore[0x2002 >> 1] & 0xFFFFu) : 0x00000001u;
        if (addr == 0xCC00206E) return 0x0001u; // VI_DTV_STATUS: component cable collegato
        // DSP Control/Status & Mailbox: modella handshake reale CPU->DSP (0xCC005000) e DSP->CPU (0xCC005004/6)
        if (addr == 0xCC005000 || addr == 0xCC005002) return 0x0000;
        if (addr == 0xCC00500A) return (uint32_t)(dspCsr & ~0x0601u);
        if (addr == 0xCC005004) {
            return dspOutMails.empty() ? 0x0000u : ((dspOutMails.front() >> 16) & 0xFFFFu);
        }
        if (addr == 0xCC005006) {
            if (dspOutMails.empty()) return 0x0000u;
            uint32_t ret = dspOutMails.front() & 0xFFFFu;
            dspOutMails.pop_front();
            return ret;
        }
        if (disc.isOpen && addr == 0xCC00503Au) {
            uint16_t lenCtrl = (uint16_t)(mmioStore[0x5036u >> 1] & 0xFFFFu);
            if (!(lenCtrl & 0x8000u) || !aiDmaArmed || aiDmaPeriodTb == 0) return 0;
            uint64_t nowTb = GetTimeBaseTicks();
            if (nowTb >= aiDmaReadyTb) return 0;
            uint32_t blocks = (lenCtrl & 0x7FFFu);
            uint64_t rem = ((aiDmaReadyTb - nowTb) * blocks) / aiDmaPeriodTb;
            return (uint32_t)std::min<uint64_t>(blocks, rem);
        }
        if (addr == 0xCC005012) return 0; // AR_INFO
        if (addr == 0xCC005020) return (arDmaMm >> 16) & 0xFFFFu;
        if (addr == 0xCC005022) return arDmaMm & 0xFFFFu;
        if (addr == 0xCC005024) return (arDmaAr >> 16) & 0xFFFFu;
        if (addr == 0xCC005026) return arDmaAr & 0xFFFFu;
        if (addr == 0xCC005028) return ((arDmaDir ? 0x8000u : 0u) | ((arDmaCnt >> 16) & 0x03FFu));
        if (addr == 0xCC00502A) return arDmaCnt & 0xFFFFu;
        if (addr == 0xCD8000C8 || addr == 0xCD8000C4 || addr == 0xCD8000C0 ||
            addr == 0xCD0000C8 || addr == 0xCD0000C4 || addr == 0xCD0000C0) return 0x00008000; // VI I2C ready/ACK
        if (addr == 0xCC006800 || (addr & 0xFFFFFF00) == 0xCD006800) return 0x00000000; // EXI channel ready
        // PI Interrupt Cause / Mask Registers (0xCC003000 / 0xCC003004); bit 16 (RSWST) active-low
        if (addr == 0xCC003000) return ComputePiIntSr() | (ios.IsStmResetHeld() ? 0u : 0x00010000u);
        if (addr == 0xCC003004) return piIntMr;

        // Audio Interface Registers (0xCD006C00..0C on Wii, sempre AI anche in modalita DOL)
        if ((addr & 0xFFFFFFF0u) == 0xCD006C00u) {
            if (addr == 0xCD006C00u) return aiCtrl;
            if (addr == 0xCD006C04u) return aiVol;
            if (addr == 0xCD006C08u) {
                if (aiCtrl & 0x01u) aiSampleCnt += 64u;
                return aiSampleCnt & 0x7FFFFFFFu;
            }
            if (addr == 0xCD006C0Cu) return aiItTarget;
            return 0;
        }

        // Hollywood IPC Registers (0xCD000000..0C, 0xCD800000..0C)
        if (addr == 0xCD000000 || addr == 0xCD800000) return ipcPpcMsg;
        if (addr == 0xCD000004 || addr == 0xCD800004) {
            return ipcCtrl;
        }
        if (addr == 0xCD000008 || addr == 0xCD800008) {
            if (ipcArmMsg != 0) return ipcArmMsg;
            static uint32_t s_ipc_ack = 0;
            s_ipc_ack ^= 0x00000001u;
            return s_ipc_ack;
        }
        if (addr == 0xCD000030 || addr == 0xCD800030) return hwIrqFlag;
        if (addr == 0xCD000034 || addr == 0xCD800034) return hwIrqMask;
        if (addr == 0xCD00000C || addr == 0xCD80000C) return 0x00000036u;
        if ((addr & 0xFE00FF00u) == 0xCC006400u) return HandleSiRead(addr, width);
        return mmioStore[(addr & 0xFFFF) >> 1];
    }

    inline void DrainSplitCpFifo() {
        if (!disc.isOpen || !(cpCr & 0x0001u)) return;
        uint32_t base = GetCp32(0x20u) & 0x1FFFFFFFu;
        uint32_t end  = GetCp32(0x24u) & 0x1FFFFFFFu;
        uint32_t wptr = GetCp32(0x34u) & 0x1FFFFFFFu;
        uint32_t rptr = GetCp32(0x38u) & 0x1FFFFFFFu;
        uint32_t brk  = GetCp32(0x3Cu) & 0x1FFFFFFFu;
        if (base == 0u || end <= base || rptr < base || rptr > end + 3u || wptr < base || wptr > end + 3u) return;
        if (rptr == wptr) return;
        uint32_t limit = (end - base) + 4u;
        const bool checkBp = (cpCr & 0x0002u) && !(cpSr & 0x0010u) && !cpBpArmed;
        if (!checkBp) {
            for (uint32_t n = 0; n < limit && rptr != wptr; ++n) {
                uint32_t va = (rptr >= 0x10000000u) ? (0x90000000u | (rptr & 0x03FFFFFFu)) : (0x80000000u | (rptr & 0x01FFFFFFu));
                gx.EnqueueByte(Read8(va));
                ++rptr;
                if (rptr > end + 3u) rptr = base;
            }
            gx.FlushFifo();
        } else {
            for (uint32_t n = 0; n < limit && rptr != wptr; ++n) {
                uint32_t va = (rptr >= 0x10000000u) ? (0x90000000u | (rptr & 0x03FFFFFFu)) : (0x80000000u | (rptr & 0x01FFFFFFu));
                gx.WriteByte(Read8(va));
                ++rptr;
                if (rptr > end + 3u) rptr = base;
                if (rptr == brk) {
                    cpBpArmed = true;
                    cpBpReadyTb = GetTimeBaseTicks() + 12000ULL;
                    break;
                }
            }
        }
        SetCp32(0x38u, rptr);
        uint32_t dist = (wptr >= rptr) ? (wptr - rptr) : ((end + 4u - rptr) + (wptr - base));
        SetCp32(0x30u, dist);
    }

    inline void HandleWgPipeWrite(uint32_t sizeBytes, uint32_t val) {
        ++g_Prof.wgCalls;
        const uint64_t wc0 = ProfCyc(), wgx0 = g_Prof.cycGxProc;
        auto RecordWg = [&]() {
            uint64_t dc = ProfCyc() - wc0;
            uint64_t dgx = g_Prof.cycGxProc - wgx0;
            g_Prof.cycWgPipe += (dc > dgx) ? (dc - dgx) : 0ULL;
        };
        if (!disc.isOpen) {
            if (sizeBytes == 4u) gx.WriteWord(val);
            else if (sizeBytes == 2u) gx.WriteHalf((uint16_t)val);
            else gx.WriteByte((uint8_t)val);
            RecordWg();
            return;
        }
        if (wgRedirected) {
            auto FlushWparLine = [&]() {
                uint32_t p = piCpWrtExact & 0x1FFFFFE0u;
                if (p >= 0x10000000u && p < 0x14000000u) {
                    uint32_t off = p & (MEM2_SIZE - 1u);
                    if (off + 32u <= MEM2_SIZE) {
                        std::memcpy(mem2 + off, wparBuf, 32u);
                        jit.InvalidateMem2OffsetFast(off);
                    }
                } else {
                    uint32_t off = p & (MEM1_SIZE - 1u);
                    if (off + 32u <= MEM1_SIZE) {
                        std::memcpy(mem1 + off, wparBuf, 32u);
                        jit.InvalidateMem1OffsetFast(off);
                    }
                }
                piCpWrtExact = p + 32u;
                uint32_t wrapBit = mmioStore[0x3014 >> 1] & 0x20000000u;
                if (!wgIsWparRedirect && piCpWrtExact > wgPiTop + 3u) {
                    piCpWrtExact = wgPiBas + (piCpWrtExact - (wgPiTop + 4u));
                    wrapBit = 0x20000000u;
                }
                mmioStore[0x3014 >> 1] = (piCpWrtExact & 0x1FFFFFE0u) | wrapBit;
                wparCount = 0u;
            };
            if (sizeBytes == 4u && wparCount <= 28u) {
                uint32_t be = WII_BYTESWAP32(val);
                std::memcpy(wparBuf + wparCount, &be, 4u);
                wparCount += 4u;
                if (wparCount == 32u) FlushWparLine();
            } else {
                auto PushByte = [&](uint8_t b) {
                    wparBuf[wparCount++] = b;
                    if (wparCount == 32u) FlushWparLine();
                };
                if (sizeBytes == 4u) {
                    PushByte((uint8_t)(val >> 24)); PushByte((uint8_t)(val >> 16));
                    PushByte((uint8_t)(val >> 8));  PushByte((uint8_t)(val & 0xFFu));
                } else if (sizeBytes == 2u) {
                    PushByte((uint8_t)((val >> 8) & 0xFFu)); PushByte((uint8_t)(val & 0xFFu));
                } else {
                    PushByte((uint8_t)(val & 0xFFu));
                }
            }
            RecordWg();
            return;
        }
        if (sizeBytes == 4u) gx.WriteWord(val);
        else if (sizeBytes == 2u) gx.WriteHalf((uint16_t)val);
        else gx.WriteByte((uint8_t)val);
        if (wgPiTop > wgPiBas) {
            const uint32_t prevExact = piCpWrtExact;
            piCpWrtExact += sizeBytes;
            if (((prevExact >> 5) != (piCpWrtExact >> 5)) || piCpWrtExact > wgPiTop + 3u) {
                uint32_t oldW = GetCp32(0x34u) & 0x1FFFFFFFu;
                uint32_t wrapBit = mmioStore[0x3014 >> 1] & 0x20000000u;
                if (piCpWrtExact > wgPiTop + 3u) {
                    piCpWrtExact = wgPiBas + (piCpWrtExact - (wgPiTop + 4u));
                    wrapBit = 0x20000000u;
                }
                uint32_t newW = piCpWrtExact & 0x1FFFFFE0u;
                mmioStore[0x3014 >> 1] = newW | wrapBit;
                if (cpCr & 0x0010u) {
                    SetCp32(0x34u, newW);
                    SetCp32(0x38u, newW);
                    SetCp32(0x30u, 0u);
                    if ((cpCr & 0x0002u) && !(cpSr & 0x0010u) && !cpBpArmed) {
                        uint32_t brk = GetCp32(0x3Cu) & 0x1FFFFFFFu;
                        if (newW == brk && oldW != newW) {
                            cpBpArmed = true;
                            cpBpReadyTb = GetTimeBaseTicks() + 12000ULL;
                        }
                    }
                }
            }
        }
        RecordWg();
    }

    // Esegue l'ucode mixer ASND (dsp_mixer.s) con stato registro fresco per comando.
    inline void AsndRunMixer() {
        uint16_t ar[4] = {0, 0, 0, 0};
        uint16_t ix[4] = {0, 0, 0, 0};
        uint16_t wr[4] = {0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
        uint16_t st[4] = {0, 0, 0, 0};
        uint16_t axl[2] = {0, 0};
        uint16_t axh[2] = {0, 0};
        uint64_t acVal[2] = {0, 0};
        uint32_t sr = 0x2000u; // s16 + clr15 + m0
        uint16_t prodL = 0, prodM = 0, prodH = 0, prodM2 = 0;

        auto getAC = [&](int r) -> int64_t { return (int64_t)acVal[r]; };
        auto setAC = [&](int r, int64_t v) { acVal[r] = (uint64_t)DspS40(v); };
        auto getACL = [&](int r) -> uint16_t { return (uint16_t)(acVal[r] & 0xFFFFu); };
        auto getACM = [&](int r) -> uint16_t { return (uint16_t)((acVal[r] >> 16) & 0xFFFFu); };
        auto setACL = [&](int r, uint16_t v) { acVal[r] = (acVal[r] & ~0xFFFFULL) | (uint64_t)v; };
        auto setACM = [&](int r, uint16_t v) { acVal[r] = (acVal[r] & ~0xFFFF0000ULL) | ((uint64_t)v << 16); };

        auto readReg = [&](int reg) -> uint16_t {
            reg &= 0x1F;
            if (reg <= 3) return ar[reg];
            if (reg <= 7) return ix[reg - 4];
            if (reg <= 11) return wr[reg - 8];
            if (reg <= 0x0F) return st[reg - 0x0C];
            if (reg == 0x10) return (uint16_t)(acVal[0] >> 32);
            if (reg == 0x11) return (uint16_t)(acVal[1] >> 32);
            if (reg == 0x13) return (uint16_t)(sr & 0xFFFFu);
            if (reg == 0x14) return prodL;
            if (reg == 0x15) return prodM;
            if (reg == 0x16) return prodH;
            if (reg == 0x17) return prodM2;
            if (reg == 0x18) return axl[0];
            if (reg == 0x19) return axl[1];
            if (reg == 0x1A) return axh[0];
            if (reg == 0x1B) return axh[1];
            if (reg == 0x1C) return getACL(0);
            if (reg == 0x1D) return getACL(1);
            if (reg == 0x1E) {
                if (sr & 0x4000u) {
                    int64_t a = getAC(0);
                    if (a != (int64_t)(int32_t)a) return a > 0 ? 0x7FFFu : 0x8000u;
                }
                return getACM(0);
            }
            if (reg == 0x1F) {
                if (sr & 0x4000u) {
                    int64_t a = getAC(1);
                    if (a != (int64_t)(int32_t)a) return a > 0 ? 0x7FFFu : 0x8000u;
                }
                return getACM(1);
            }
            return 0;
        };
        auto writeReg = [&](int reg, uint16_t val) {
            reg &= 0x1F;
            if (reg <= 3) { ar[reg] = val; return; }
            if (reg <= 7) { ix[reg - 4] = val; return; }
            if (reg <= 11) { wr[reg - 8] = val; return; }
            if (reg <= 0x0F) { st[reg - 0x0C] = val; return; }
            if (reg == 0x10 || reg == 0x11) {
                int r = reg - 0x10;
                uint32_t h = (uint32_t)(int32_t)(int8_t)(val & 0xFFu);
                acVal[r] = (acVal[r] & 0xFFFFFFFFULL) | ((uint64_t)h << 32);
                return;
            }
            if (reg == 0x13) { sr = (uint32_t)(val & ~0x0100u); return; }
            if (reg == 0x14) { prodL = val; return; }
            if (reg == 0x15) { prodM = val; return; }
            if (reg == 0x16) { prodH = (uint16_t)(val & 0xFFu); return; }
            if (reg == 0x17) { prodM2 = val; return; }
            if (reg == 0x18) { axl[0] = val; return; }
            if (reg == 0x19) { axl[1] = val; return; }
            if (reg == 0x1A) { axh[0] = val; return; }
            if (reg == 0x1B) { axh[1] = val; return; }
            if (reg == 0x1C) { setACL(0, val); return; }
            if (reg == 0x1D) { setACL(1, val); return; }
            if (reg == 0x1E || reg == 0x1F) {
                int r = reg - 0x1E;
                setACM(r, val);
                if (sr & 0x4000u) {
                    uint32_t h = (uint32_t)(int32_t)(int16_t)val;
                    acVal[r] = (acVal[r] & 0xFFFF0000ULL) | ((uint64_t)h << 32);
                }
                return;
            }
        };

        auto dmemRead = [&](uint16_t addr) -> uint16_t {
            if (addr >= 0x10u && addr < 0x30u) return dspAsndReg[addr - 0x10u];
            if (addr >= 0x34u && addr < 0x44u) return dspAsndSamp[addr - 0x34u];
            if (addr >= 0x54u && addr < 0x854u) return dspAsndSnd[addr - 0x54u];
            return 0;
        };
        auto dmemWrite = [&](uint16_t addr, uint16_t v) {
            if (addr >= 0x10u && addr < 0x30u) { dspAsndReg[addr - 0x10u] = v; return; }
            if (addr >= 0x34u && addr < 0x44u) { dspAsndSamp[addr - 0x34u] = v; return; }
            if (addr >= 0x54u && addr < 0x854u) { dspAsndSnd[addr - 0x54u] = v; return; }
            if (addr == 0x0002u) dspAsndReturn = v;
        };

        auto updSR64 = [&](int64_t value, bool carry, bool overflow) {
            sr &= ~0x003Fu;
            if (carry) sr |= 0x0001u;
            if (overflow) sr |= 0x0082u;
            if (value == 0) sr |= 0x0004u;
            if (value < 0) sr |= 0x0008u;
            if (value != (int64_t)(int32_t)value) sr |= 0x0010u;
            int64_t top = value & 0xC0000000LL;
            if (top == 0 || top == 0xC0000000LL) sr |= 0x0020u;
        };
        auto updSR16 = [&](int16_t value, bool carry, bool overflow, bool overS32) {
            sr &= ~0x003Fu;
            if (carry) sr |= 0x0001u;
            if (overflow) sr |= 0x0082u;
            if (value == 0) sr |= 0x0004u;
            if (value < 0) sr |= 0x0008u;
            if (overS32) sr |= 0x0010u;
            uint16_t uv = (uint16_t)value;
            if ((uv >> 14) == 0u || (uv >> 14) == 3u) sr |= 0x0020u;
        };
        auto isOverflow = [](int64_t a, int64_t b, int64_t res) -> bool { return (((a ^ res) & (b ^ res)) < 0); };
        auto updSR64Add = [&](int64_t a, int64_t b, int64_t res) { updSR64(res, (uint64_t)a > (uint64_t)res, isOverflow(a, b, res)); };
        auto updSR64Sub = [&](int64_t a, int64_t b, int64_t res) { updSR64(res, (uint64_t)a >= (uint64_t)res, isOverflow(a, -b, res)); };
        auto checkCond = [&](int cc) -> bool {
            bool carry = (sr & 0x01u) != 0, over = (sr & 0x02u) != 0, zero = (sr & 0x04u) != 0;
            bool sign = (sr & 0x08u) != 0, over32 = (sr & 0x10u) != 0, top2 = (sr & 0x20u) != 0;
            bool lz = (sr & 0x40u) != 0;
            bool less = (over != sign);
            bool condB = (!(over32 || top2)) || zero;
            switch (cc & 0xF) {
                case 0x0: return !less;
                case 0x1: return less;
                case 0x2: return !less && !zero;
                case 0x3: return less || zero;
                case 0x4: return !zero;
                case 0x5: return zero;
                case 0x6: return !carry;
                case 0x7: return carry;
                case 0x8: return !over32;
                case 0x9: return over32;
                case 0xA: return !condB;
                case 0xB: return condB;
                case 0xC: return !lz;
                case 0xD: return lz;
                case 0xE: return over;
                default: return true;
            }
        };

        auto clrAcc = [&](int r) { setAC(r, 0); updSR64(0, false, false); };
        auto tstAcc = [&](int r) { updSR64(getAC(r), false, false); };
        auto andfAcc = [&](int r, uint16_t imm) { if ((getACM(r) & imm) == 0u) sr |= 0x40u; else sr &= ~0x40u; };
        auto andcfAcc = [&](int r, uint16_t imm) { if ((getACM(r) & imm) == imm) sr |= 0x40u; else sr &= ~0x40u; };
        auto isOverS32 = [&](int r) { int64_t a = getAC(r); return a != (int64_t)(int32_t)a; };
        auto andiAcc = [&](int r, uint16_t imm) {
            uint16_t m = (uint16_t)(getACM(r) & imm);
            setACM(r, m);
            updSR16((int16_t)m, false, false, isOverS32(r));
        };
        auto xoriAcc = [&](int r, uint16_t imm) {
            uint16_t m = (uint16_t)(getACM(r) ^ imm);
            setACM(r, m);
            updSR16((int16_t)m, false, false, isOverS32(r));
        };
        auto lslAcc = [&](int r, int sh) {
            uint64_t acc = (uint64_t)getAC(r);
            acc <<= sh;
            setAC(r, (int64_t)acc);
            updSR64(getAC(r), false, false);
        };
        auto lsrAcc = [&](int r, int sh) {
            uint64_t acc = ((uint64_t)getAC(r)) & 0xFFFFFFFFFFULL;
            acc >>= sh;
            setAC(r, (int64_t)acc);
            updSR64(getAC(r), false, false);
        };
        auto asrAcc = [&](int r, int sh) {
            int64_t acc = getAC(r) >> sh;
            setAC(r, acc);
            updSR64(getAC(r), false, false);
        };
        auto addAcc = [&](int d) {
            int64_t a = getAC(d), b = getAC(1 - d);
            setAC(d, a + b);
            updSR64Add(a, b, getAC(d));
        };
        auto subAcc = [&](int d) {
            int64_t a = getAC(d), b = getAC(1 - d);
            setAC(d, a - b);
            updSR64Sub(a, b, getAC(d));
        };
        auto addaxlAcc = [&](int d, int s) {
            int64_t a = getAC(d);
            int64_t ax = (int64_t)(uint16_t)axl[s];
            setAC(d, (int64_t)((uint64_t)a + (uint64_t)ax));
            updSR64Add(a, ax, getAC(d));
        };
        auto decmAcc = [&](int d) {
            int64_t a = getAC(d);
            setAC(d, a - 0x10000);
            updSR64Sub(a, 0x10000, getAC(d));
        };
        auto addiAcc = [&](int d, uint16_t imm16) {
            int64_t imm = ((int64_t)(int16_t)imm16) * 65536;
            int64_t a = getAC(d);
            setAC(d, a + imm);
            updSR64Add(a, imm, getAC(d));
        };
        auto cmpiAcc = [&](int r, uint16_t imm16) {
            int64_t imm = ((int64_t)(int16_t)imm16) * 65536;
            int64_t a = getAC(r);
            int64_t res = DspS40(a - imm);
            updSR64Sub(a, imm, res);
        };
        auto cmpAcc = [&]() {
            int64_t a = getAC(0), b = getAC(1);
            int64_t res = DspS40(a - b);
            updSR64Sub(a, b, res);
        };
        auto movaxAcc = [&](int d, int s) {
            uint32_t u = ((uint32_t)axh[s] << 16) | axl[s];
            int64_t v = (int64_t)(int32_t)u;
            setAC(d, v);
            updSR64(v, false, false);
        };
        auto setLongProduct = [&](int64_t v) {
            uint64_t u = (uint64_t)v & 0xFFFFFFFFFFULL;
            prodL = (uint16_t)u;
            prodM = (uint16_t)(u >> 16);
            prodH = (uint16_t)((u >> 32) & 0xFFu);
            prodM2 = (uint16_t)(u >> 48);
        };
        auto getLongProduct = [&]() -> int64_t {
            int64_t v = (int64_t)(int8_t)(uint8_t)prodH;
            v *= 4294967296LL;
            int64_t low = (int64_t)prodM + (int64_t)prodM2;
            low *= 65536;
            low |= (int64_t)prodL;
            return v + low;
        };
        auto mulAcc = [&](int s) {
            int64_t p = (int64_t)(int16_t)axh[s] * (int64_t)(int16_t)axl[s];
            if (!(sr & 0x2000u)) p *= 2;
            setLongProduct(p);
        };
        auto movpAcc = [&](int d) {
            int64_t acc = getLongProduct();
            setAC(d, acc);
            updSR64(acc, false, false);
        };

        auto loadSmpAlign = [&]() {
            writeReg(0x1C, ix[3]); // mrr ACL0, IX3
            lsrAcc(0, 5);
            lslAcc(0, 5);
            AsndLoadSamp(ix[2], ix[3], true);
            ar[2] = 0x34u;
        };
        auto changeBuffer = [&]() {
            clrAcc(0);
            writeReg(0x1E, dmemRead(0x10u + 22u));
            writeReg(0x1C, dmemRead(0x10u + 23u));
            dmemWrite(0x10u + 16u, readReg(0x1E));
            dmemWrite(0x10u + 17u, readReg(0x1C));
            writeReg(0x04, readReg(0x1E));
            writeReg(0x05, readReg(0x1C));
            writeReg(0x1E, dmemRead(0x10u + 20u));
            writeReg(0x1C, dmemRead(0x10u + 21u));
            dmemWrite(0x10u + 8u, readReg(0x1E));
            dmemWrite(0x10u + 9u, readReg(0x1C));
            writeReg(0x0A, readReg(0x1E));
            writeReg(0x0B, readReg(0x1C));
            writeReg(0x1E, dmemRead(0x10u + 18u));
            writeReg(0x1C, dmemRead(0x10u + 19u));
            dmemWrite(0x10u + 6u, readReg(0x1E));
            dmemWrite(0x10u + 7u, readReg(0x1C));
            dmemWrite(0x10u + 24u, readReg(0x1E));
            dmemWrite(0x10u + 25u, readReg(0x1C));
            writeReg(0x06, readReg(0x1E));
            writeReg(0x07, readReg(0x1C));
            writeReg(0x1F, dmemRead(0x10u + 5u));
            andcfAcc(1, 0x0100u);
            if (checkCond(0xD)) return; // retlz (SETLOOP)
            uint16_t h0 = readReg(0x10);
            dmemWrite(0x10u + 18u, h0);
            dmemWrite(0x10u + 19u, h0);
            dmemWrite(0x10u + 20u, h0);
            dmemWrite(0x10u + 21u, h0);
        };
        auto storeDatasEnd = [&]() {
            dmemWrite(0x10u + 6u, ix[2]);
            dmemWrite(0x10u + 7u, ix[3]);
            dmemWrite(0x10u + 13u, axh[0]);
            dmemWrite(0x10u + 12u, axh[1]);
        };

        const int fmt = (int)(dspAsndReg[5] & 7u);

        // start_main
        writeReg(0x08, 48000u);
        writeReg(0x1A, dmemRead(0x10u + 13u)); // AXH0 <- SMP_R
        writeReg(0x1B, dmemRead(0x10u + 12u)); // AXH1 <- SMP_L
        clrAcc(0);
        writeReg(0x1E, dmemRead(0x10u + 5u)); // FLAGSL
        andcfAcc(0, 0x0200u);
        if (checkCond(0xD)) { // jlz end_main (PAUSE)
            AsndStoreStruct();
            QueueAsndReply(0xDCD10000u | dspAsndReturn);
            if (dspMixLogCount < 8u) { ++dspMixLogCount; Log("[DSP] mixer pause vect=" + HexStr(dspAsndVectPhys) + " flags=" + HexStr((uint32_t)dspAsndReg[5])); }
            return;
        }
        writeReg(0x1E, dmemRead(0x10u + 6u)); // ADDRH_SMP
        writeReg(0x1C, dmemRead(0x10u + 7u)); // ADDRL_SMP
        tstAcc(0);
        if (checkCond(0x5)) { // addr == 0
            writeReg(0x18, 4u);
            dspAsndReturn = readReg(0x18);
            changeBuffer();
            tstAcc(0);
            if (checkCond(0x5)) { // save_datas_end
                storeDatasEnd();
                AsndStoreStruct();
                QueueAsndReply(0xDCD10000u | dspAsndReturn);
                return;
            }
        }
        writeReg(0x06, readReg(0x1E)); // IX2
        writeReg(0x07, readReg(0x1C)); // IX3
        writeReg(0x0A, dmemRead(0x10u + 8u)); // r0a = ADDREH
        writeReg(0x0B, dmemRead(0x10u + 9u)); // r0b = ADDREL
        ar[1] = 0x54u; // AR1 = MEM_SND
        writeReg(0x18, 1024u); // AXL0 = NUM_SAMPLES

        // delay section
        clrAcc(0);
        clrAcc(1);
        writeReg(0x10, dmemRead(0x10u + 2u)); // ACH0 = DELAYH
        writeReg(0x1E, dmemRead(0x10u + 3u)); // ACM0 = DELAYL
        tstAcc(0);
        if (!checkCond(0x5)) { // delay != 0
            writeReg(0x1A, 0u);
            writeReg(0x1B, 0u);
            writeReg(0x1F, readReg(0x18)); // ACM1 = AXL0 (1024)
            for (;;) {
                ar[1] = (uint16_t)(ar[1] + 1u);
                ar[1] = (uint16_t)(ar[1] + 1u);
                decmAcc(1);
                if (checkCond(0x5)) { // exit_delay1
                    decmAcc(0);
                    dmemWrite(0x10u + 2u, readReg(0x10));
                    dmemWrite(0x10u + 3u, readReg(0x1E));
                    writeReg(0x18, 0u);
                    break;
                }
                decmAcc(0);
                if (checkCond(0x5)) { // exit_delay2
                    dmemWrite(0x10u + 2u, readReg(0x10));
                    dmemWrite(0x10u + 3u, readReg(0x1E));
                    writeReg(0x18, getACL(1));
                    break;
                }
            }
        }

        // no_delay
        loadSmpAlign();
        writeReg(0x04, dmemRead(0x10u + 16u)); // IX0 = LEFT_VOLUME
        writeReg(0x05, dmemRead(0x10u + 17u)); // IX1 = RIGHT_VOLUME
        clrAcc(0);
        writeReg(0x10, dmemRead(0x10u + 10u)); // ACH0 = FREQH
        writeReg(0x1E, dmemRead(0x10u + 11u)); // ACM0 = FREQL
        clrAcc(1);
        writeReg(0x1F, readReg(0x08)); // ACM1 = 48000
        cmpAcc();
        const bool slowFetch = checkCond(0x2); // G: freq > 48000
        const int mixCount = (int)readReg(0x18); // bloop AXL0

        for (int si = 0; si < mixCount; ++si) {
            // Mix right sample
            writeReg(0x1C, dmemRead(ar[1]));
            movaxAcc(1, 1);
            lslAcc(0, 24);
            asrAcc(0, 8);
            addAcc(0);
            cmpiAcc(0, 32767u);
            if (checkCond(0x3)) {
                cmpiAcc(0, 0x8000u);
                if (checkCond(0x3)) writeReg(0x1E, 0x8000u);
            } else {
                writeReg(0x1E, 32767u);
            }
            dmemWrite(ar[1], readReg(0x1E));
            ar[1] = (uint16_t)(ar[1] + 1u);

            // Mix left sample
            writeReg(0x1C, dmemRead(ar[1]));
            movaxAcc(1, 0);
            lslAcc(0, 24);
            asrAcc(0, 8);
            addAcc(0);
            cmpiAcc(0, 32767u);
            if (checkCond(0x3)) {
                cmpiAcc(0, 0x8000u);
                if (checkCond(0x3)) writeReg(0x1E, 0x8000u);
            } else {
                writeReg(0x1E, 32767u);
            }
            dmemWrite(ar[1], readReg(0x1E));
            ar[1] = (uint16_t)(ar[1] + 1u);

            // counter += freq; fetch only if S > 48000<<16 (or S < 0)
            clrAcc(1);
            writeReg(0x11, dmemRead(0x10u + 14u)); // COUNTERH
            writeReg(0x1F, dmemRead(0x10u + 15u)); // COUNTERL
            clrAcc(0);
            writeReg(0x10, dmemRead(0x10u + 10u)); // FREQH
            writeReg(0x1E, dmemRead(0x10u + 11u)); // FREQL
            addAcc(1);
            clrAcc(0);
            writeReg(0x1E, readReg(0x08)); // 48000
            cmpAcc();
            if (!checkCond(0x6)) { // jrnc not taken
                dmemWrite(0x10u + 14u, readReg(0x11));
                dmemWrite(0x10u + 15u, readReg(0x1F));
                continue;
            }

            bool goNewBuffer = false;
            if (!slowFetch) {
                // get_sample
                subAcc(1);
                dmemWrite(0x10u + 14u, readReg(0x11));
                dmemWrite(0x10u + 15u, readReg(0x1F));
                clrAcc(0);
                writeReg(0x1E, ix[2]);
                writeReg(0x1C, ix[3]);
                writeReg(0x19, dmemRead(0x10u + 4u)); // AXL1 = FLAGSH
                addaxlAcc(0, 1);
                clrAcc(1);
                writeReg(0x1F, readReg(0x0A));
                writeReg(0x1D, readReg(0x0B));
                cmpAcc();
                if (checkCond(0x7)) { // jc get_new_buffer
                    goNewBuffer = true;
                } else {
                    writeReg(0x06, readReg(0x1E));
                    writeReg(0x07, readReg(0x1C));
                }
            } else {
                // get_sample2
                subAcc(1);
                for (int guard = 0; ; ++guard) {
                    if (guard > 100000) {
                        if (dspMixLogCount < 8u) {
                            ++dspMixLogCount;
                            Log("[DSP] get_sample2 guard exceeded freq=" + HexStr(((uint32_t)dspAsndReg[10] << 16) | dspAsndReg[11]));
                        }
                        break;
                    }
                    clrAcc(0);
                    writeReg(0x1E, ix[2]);
                    writeReg(0x1C, ix[3]);
                    writeReg(0x19, dmemRead(0x10u + 4u));
                    addaxlAcc(0, 1);
                    writeReg(0x06, readReg(0x1E));
                    writeReg(0x07, readReg(0x1C));
                    writeReg(0x1E, readReg(0x1C));
                    andfAcc(0, 0x001Fu);
                    if (checkCond(0xD)) loadSmpAlign();
                    clrAcc(0);
                    writeReg(0x1E, readReg(0x08));
                    cmpAcc();
                    if (!checkCond(0x3)) break; // jle get_sample2
                }
                dmemWrite(0x10u + 14u, readReg(0x11));
                dmemWrite(0x10u + 15u, readReg(0x1F));
                writeReg(0x1E, ix[2]);
                writeReg(0x1C, ix[3]);
                clrAcc(1);
                writeReg(0x1F, readReg(0x0A));
                writeReg(0x1D, readReg(0x0B));
                cmpAcc();
                if (checkCond(0x7)) goNewBuffer = true;
            }

            bool zeroSamples = false;
            if (goNewBuffer) {
                writeReg(0x18, 4u);
                dspAsndReturn = readReg(0x18);
                changeBuffer();
                tstAcc(0);
                if (checkCond(0x5)) { // jeq zero_samples
                    zeroSamples = true;
                } else {
                    loadSmpAlign();
                }
            }
            if (zeroSamples) {
                writeReg(0x1A, 0u);
                writeReg(0x1B, 0u);
            } else {
                // jump_load_smp_addr
                acVal[0] = ((uint64_t)ix[3] << 16) | (uint64_t)ix[3];
                asrAcc(0, 1);
                andiAcc(0, 0x000Fu);
                if (checkCond(0xD)) { // jeq jump_load_smp_dma
                    AsndLoadSamp(ix[2], ix[3], false);
                    ar[2] = 0x34u;
                } else {
                    addiAcc(0, 0x0034u);
                    ar[2] = readReg(0x1E);
                }
                switch (fmt) {
                    case 0: { // mono_8bits
                        writeReg(0x1F, ix[3]);
                        writeReg(0x1C, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        andfAcc(1, 0x0001u);
                        if (checkCond(0xD)) lsrAcc(0, 8);
                        lslAcc(0, 8);
                        writeReg(0x1B, getACL(0));
                        writeReg(0x1A, getACL(0));
                        break;
                    }
                    case 4: { // mono_8bits_unsigned
                        writeReg(0x1F, ix[3]);
                        writeReg(0x1C, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        andfAcc(1, 0x0001u);
                        if (checkCond(0xD)) lsrAcc(0, 8);
                        lslAcc(0, 24);
                        xoriAcc(0, 0x8000u);
                        writeReg(0x1B, readReg(0x1E));
                        writeReg(0x1A, readReg(0x1E));
                        break;
                    }
                    case 1: { // mono_16bits
                        writeReg(0x1B, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        writeReg(0x1A, readReg(0x1B));
                        break;
                    }
                    case 5: { // mono_16bits_le
                        writeReg(0x1E, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        writeReg(0x1C, readReg(0x1E));
                        lslAcc(0, 8);
                        writeReg(0x1B, readReg(0x1E));
                        writeReg(0x1A, readReg(0x1E));
                        break;
                    }
                    case 2: { // stereo_8bits
                        writeReg(0x1C, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        writeReg(0x1E, readReg(0x1C));
                        andiAcc(0, 0xFF00u);
                        writeReg(0x1A, readReg(0x1E));
                        lslAcc(0, 8);
                        writeReg(0x1B, getACL(0));
                        break;
                    }
                    case 6: { // stereo_8bits_unsigned
                        writeReg(0x1E, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        xoriAcc(0, 0x8080u);
                        writeReg(0x1C, readReg(0x1E));
                        andiAcc(0, 0xFF00u);
                        writeReg(0x1A, readReg(0x1E));
                        lslAcc(0, 8);
                        writeReg(0x1B, getACL(0));
                        break;
                    }
                    case 3: { // stereo_16bits
                        writeReg(0x1A, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        writeReg(0x1B, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        break;
                    }
                    case 7: { // stereo_16bits_le
                        writeReg(0x1E, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        writeReg(0x1F, dmemRead(ar[2]));
                        ar[2] = (uint16_t)(ar[2] + 1u);
                        writeReg(0x1D, readReg(0x1F));
                        writeReg(0x1C, readReg(0x1E));
                        lslAcc(1, 8);
                        lslAcc(0, 8);
                        writeReg(0x1B, readReg(0x1F));
                        writeReg(0x1A, readReg(0x1E));
                        break;
                    }
                    default:
                        writeReg(0x1A, 0u);
                        writeReg(0x1B, 0u);
                        break;
                }
            }
            // out_samp
            writeReg(0x18, ix[0]); // AXL0 = IX0
            mulAcc(0);
            movpAcc(0);
            asrAcc(0, 8);
            writeReg(0x1A, getACL(0)); // AXH0
            writeReg(0x19, ix[1]); // AXL1 = IX1
            mulAcc(1);
            movpAcc(0);
            asrAcc(0, 8);
            writeReg(0x1B, getACL(0)); // AXH1
        }

        // end_process
        clrAcc(0);
        writeReg(0x1E, ix[2]);
        writeReg(0x1C, ix[3]);
        tstAcc(0);
        if (checkCond(0x5)) {
            writeReg(0x18, 4u);
            dspAsndReturn = readReg(0x18);
            changeBuffer();
        }
        // save_datas_end + end_main
        storeDatasEnd();
        AsndStoreStruct();
        QueueAsndReply(0xDCD10000u | dspAsndReturn);
    }

    // ================= DSP ASND (mixer software libogc) =================
    static inline uint16_t DspBe16(const uint8_t* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
    static inline void DspPutBe16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
    static inline int64_t DspS40(int64_t v) {
        uint64_t u = (uint64_t)v & 0xFFFFFFFFFFULL;
        if (u & 0x8000000000ULL) u |= 0xFFFFFF0000000000ULL;
        return (int64_t)u;
    }
    bool AsndLoadStruct() {
        if (dspAsndVectPhys == 0u) return false;
        const uint8_t* p = GuestToHost(dspAsndVectPhys, 64u);
        if (!p) return false;
        for (int i = 0; i < 32; ++i) dspAsndReg[i] = DspBe16(p + i * 2);
        if (dspStructLogCount < 8u) {
            ++dspStructLogCount;
            uint32_t out = ((uint32_t)dspAsndReg[0] << 16) | dspAsndReg[1];
            uint32_t freq = ((uint32_t)dspAsndReg[10] << 16) | dspAsndReg[11];
            Log("[DSP] struct load vect=" + HexStr(dspAsndVectPhys) + " out=" + HexStr(out) +
                " flags=" + HexStr((uint32_t)dspAsndReg[5]) + " fmt=" + std::to_string(dspAsndReg[5] & 7u) +
                " freq=" + HexStr(freq) + " delay=" + HexStr(((uint32_t)dspAsndReg[2] << 16) | dspAsndReg[3]));
        }
        return true;
    }
    bool AsndStoreStruct() {
        if (dspAsndVectPhys == 0u) return false;
        uint8_t* p = const_cast<uint8_t*>(GuestToHost(dspAsndVectPhys, 64u));
        if (!p) return false;
        for (int i = 0; i < 32; ++i) DspPutBe16(p + i * 2, dspAsndReg[i]);
        return true;
    }
    bool AsndDmaGuestToSnd() {
        uint32_t addr = ((((uint32_t)dspAsndReg[0] << 16) | dspAsndReg[1]) & ~1u);
        const uint8_t* p = GuestToHost(addr, 4096u);
        if (!p) return false;
        for (int i = 0; i < 2048; ++i) dspAsndSnd[i] = DspBe16(p + i * 2);
        return true;
    }
    bool AsndDmaSndToGuest() {
        uint32_t addr = ((((uint32_t)dspAsndReg[0] << 16) | dspAsndReg[1]) & ~1u);
        if (addr == 0u) return false;
        uint8_t* p = const_cast<uint8_t*>(GuestToHost(addr, 4096u));
        if (!p) return false;
        for (int i = 0; i < 2048; ++i) DspPutBe16(p + i * 2, dspAsndSnd[i]);
        return true;
    }
    void AsndLoadSamp(uint32_t ix2, uint32_t ix3, bool align32) {
        uint32_t mask = align32 ? ~0x1Fu : ~1u;
        uint32_t phys = ((ix2 & 0xFFFFu) << 16) | (ix3 & mask);
        const uint8_t* p = GuestToHost(phys, 32u);
        if (!p) { std::memset(dspAsndSamp, 0, sizeof(dspAsndSamp)); return; }
        for (int i = 0; i < 16; ++i) dspAsndSamp[i] = DspBe16(p + i * 2);
    }
    void QueueAsndReply(uint32_t value) {
        dspAsndReplies.push_back({ value, GetTimeBaseTicks() + 3000ULL });
    }
    void TryPushDspBootSync() {
        if (dspIromBootPending && !dspTaskBooted && !(dspCsr & 0x0004u) && dspOutMails.empty() && !(dspCsr & 0x0080u)) {
            dspIromBootPending = false;
            dspOutMails.push_back(0x8071FEEDu);
            ++dspBootSyncCount;
            if (dspBootSyncCount <= 8u) {
                Log("[DSP] boot sync 0x8071FEED #" + std::to_string(dspBootSyncCount) + " csr=" + HexStr(dspCsr));
            }
        }
    }
    inline void ProcessAsndCommand(uint16_t cmd) {
        ++dspAsndCmdCount;
        if (dspCmdLogCount < 40u || (dspAsndCmdCount & 511u) == 0u) {
            if (dspCmdLogCount < 40u) ++dspCmdLogCount;
            uint32_t out = ((uint32_t)dspAsndReg[0] << 16) | dspAsndReg[1];
            Log("[DSP] cmd=" + HexStr((uint32_t)cmd) + " n=" + std::to_string(dspAsndCmdCount) +
                " vect=" + HexStr(dspAsndVectPhys) + " out=" + HexStr(out));
        }
        switch (cmd) {
            case 0x111:
                dspAsndReturn = 4;
                AsndLoadStruct();
                std::memset(dspAsndSnd, 0, sizeof(dspAsndSnd));
                AsndRunMixer();
                break;
            case 0x112:
                dspAsndReturn = 4;
                AsndLoadStruct();
                AsndDmaGuestToSnd();
                AsndRunMixer();
                break;
            case 0x222:
                dspAsndReturn = 4;
                AsndLoadStruct();
                AsndRunMixer();
                break;
            case 0x666:
                AsndDmaSndToGuest();
                QueueAsndReply(0xDCD10004u);
                break;
            case 0x999:
                QueueAsndReply(0xDCD10003u);
                break;
            case 0x777:
            case 0x888:
                break;
            default:
                QueueAsndReply(0xDCD10004u);
                break;
        }
    }

    // DMA ARAM <-> MRAM (0xCC005020..0xCC00502A): su Wii ARAM = MEM2 (EXRAM).
    // La scrittura su AR_DMA_CNT_L (0x...2A) avvia il trasferimento.
    inline void DoAramDma() {
        uint32_t count = arDmaCnt & 0x03FFFFFFu;
        uint32_t mm = arDmaMm;
        uint32_t ar = arDmaAr;
        while (count > 0u) {
            uint32_t chunk = std::min(count, 32u);
            uint8_t* arPtr = mem2 + (ar & (uint32_t)(MEM2_SIZE - 1u));
            uint8_t* mmPtr = const_cast<uint8_t*>(GuestToHost(mm, chunk));
            if (!mmPtr) break;
            if (arDmaDir) std::memcpy(mmPtr, arPtr, chunk);   // ARAM -> MRAM
            else std::memcpy(arPtr, mmPtr, chunk);            // MRAM -> ARAM
            mm += chunk;
            ar += chunk;
            count -= chunk;
        }
        dspDmaDone = true;
        dspCsr |= 0x0020u; // ARINT
    }

    // Mixer AX Wii (ucode "new": PB senza campo updates, filtro biquad presente).
    // Frame AX: 96 campioni @ 32 kHz (3 ms); buffer AI in memoria formato R,L.
    // Layout PB (offset byte): 0 next_pb, 8 src_type, 12 mixer_control,
    // 16 running, 20 mixer[12] vol/delta, 68 itd, 82 dpop[12],
    // 106 vol_env, 110 audio_addr, 126 adpcm, 166 src, 180 loop_info,
    // 186 lpf, 194 biquad, 214 remote, 216 remote_mixer_control,
    // 218 remote_mixer[8], 250 remote_dpop, 266 remote_src, 276 remote_iir.
    inline void ProcessAxCommandList(uint32_t listAddr) {
        ++g_Prof.axCalls;
        struct AxScope { uint64_t t0; ~AxScope() { g_Prof.usAx += ProfUs() - t0; } } axScope{ ProfUs() };
        if (!disc.isOpen || listAddr == 0u) return;
        if (!mem1 || !mem2) return;

        auto readU8P = [&](uint32_t phys) -> uint8_t {
            const uint8_t* p = GuestToHost(phys, 1u);
            return p ? *p : 0u;
        };
        auto readU16P = [&](uint32_t phys) -> uint16_t {
            const uint8_t* p = GuestToHost(phys, 2u);
            return p ? (uint16_t)(((uint16_t)p[0] << 8) | p[1]) : 0u;
        };
        auto writeU16V = [&](uint32_t va, uint16_t v) {
            uint8_t* p = const_cast<uint8_t*>(GuestToHost(va & 0x1FFFFFFFu, 2u));
            if (p) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFFu); }
        };
        auto writeU32V = [&](uint32_t va, uint32_t v) {
            uint8_t* p = const_cast<uint8_t*>(GuestToHost(va & 0x1FFFFFFFu, 4u));
            if (p) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)((v >> 16) & 0xFFu); p[2] = (uint8_t)((v >> 8) & 0xFFu); p[3] = (uint8_t)(v & 0xFFu); }
        };
        auto readU8V  = [&](uint32_t va) -> uint8_t  { return readU8P(va & 0x1FFFFFFFu); };
        auto readU16V = [&](uint32_t va) -> uint16_t { return readU16P(va & 0x1FFFFFFFu); };
        auto readU32V = [&](uint32_t va) -> uint32_t {
            const uint8_t* p = GuestToHost(va & 0x1FFFFFFFu, 4u);
            return p ? (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]) : 0u;
        };
        auto readS32At = [&](uint32_t addr) -> int32_t {
            const uint8_t* p = GuestToHost(addr & 0x1FFFFFFFu, 4u);
            return p ? (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]) : 0;
        };
        auto writeS32At = [&](uint32_t addr, int32_t v) {
            uint8_t* p = const_cast<uint8_t*>(GuestToHost(addr & 0x1FFFFFFFu, 4u));
            if (p) { uint32_t u = (uint32_t)v; p[0] = (uint8_t)(u >> 24); p[1] = (uint8_t)(u >> 16); p[2] = (uint8_t)(u >> 8); p[3] = (uint8_t)u; }
        };
        auto writeS16At = [&](uint32_t addr, int16_t v) {
            uint8_t* p = const_cast<uint8_t*>(GuestToHost(addr & 0x1FFFFFFFu, 2u));
            if (p) { uint16_t u = (uint16_t)v; p[0] = (uint8_t)(u >> 8); p[1] = (uint8_t)u; }
        };
        auto clampS16 = [](int32_t v) -> int16_t { return (int16_t)std::clamp(v, -32768, 32767); };

        // Buffer di mixaggio: 0 mainL 1 mainR 2 mainS | 3 auxA L/R/S | 6 auxB |
        // 9 auxC | 12..19 wiimote (main/aux x4, 18 campioni @ 6 kHz)
        constexpr int NBUF = 20;
        constexpr int NS = 96;
        constexpr int NWM = 18;
        int32_t buf[NBUF][NS]{};
        auto bufCount = [](int b) -> int { return b >= 12 ? NWM : NS; };

        auto volumeRamp = [](uint16_t from, uint16_t to, uint16_t* out, int n) {
            float cur = (float)from;
            for (int i = 0; i < n; ++i) {
                cur += ((float)to - (float)from) / (float)n;
                out[i] = (uint16_t)cur;
            }
        };

        auto InitBuffers = [&](uint32_t initAddr) {
            std::memset(buf, 0, sizeof(buf));
            if (initAddr == 0u) return;
            for (int b = 0; b < NBUF; ++b) {
                uint32_t e = initAddr + (uint32_t)b * 6u;
                int32_t value = (int32_t)readU32V(e);
                int32_t delta = (int16_t)readU16V(e + 4u);
                if (value != 0)
                    for (int j = 0; j < bufCount(b); ++j) buf[b][j] = value + j * delta;
            }
        };

        uint32_t activeVoices = 0u;

        auto ProcessVoice = [&](uint32_t pb) {
            if (readU16V(pb + 16u) != 1u) return;

            uint16_t loopFlag = readU16V(pb + 110u);
            uint16_t fmt      = readU16V(pb + 112u);
            uint32_t loopAddr = readU32V(pb + 114u);
            uint32_t endAddr  = readU32V(pb + 118u);
            uint32_t curAddr  = readU32V(pb + 122u);
            if (endAddr == 0u) return;

            int16_t coefs[16]{};
            if (fmt == 0u) {
                for (int c = 0; c < 16; ++c) coefs[c] = (int16_t)readU16V(pb + 126u + (uint32_t)c * 2u);
            }
            uint8_t predScale = readU8V(pb + 161u);
            int16_t yn1 = (int16_t)readU16V(pb + 162u);
            int16_t yn2 = (int16_t)readU16V(pb + 164u);

            uint32_t ratio = readU32V(pb + 166u);
            if (ratio == 0u) ratio = 0x00010000u;
            uint32_t frac = readU16V(pb + 170u);
            int16_t prevSmp = (int16_t)readU16V(pb + 176u);
            int16_t curSmp  = (int16_t)readU16V(pb + 178u);

            int32_t veVol   = (int32_t)readU16V(pb + 106u);
            int32_t veDelta = (int16_t)readU16V(pb + 108u);

            auto nextSample = [&](bool& stopped) -> int16_t {
                if (curAddr > endAddr) {
                    if (loopFlag) {
                        curAddr = loopAddr;
                        if (fmt == 0u) {
                            uint8_t lps = readU8V(pb + 181u);
                            int16_t lyn1 = (int16_t)readU16V(pb + 182u);
                            int16_t lyn2 = (int16_t)readU16V(pb + 184u);
                            if (lps != 0u || lyn1 != 0 || lyn2 != 0) {
                                predScale = lps;
                                yn1 = lyn1;
                                yn2 = lyn2;
                            } else if ((curAddr & 0xFu) < 2u) {
                                predScale = readU8P(((curAddr & ~0xFu) >> 1) & 0x1FFFFFFFu);
                                curAddr = (curAddr & ~0xFu) + 2u;
                            }
                        }
                    } else {
                        stopped = true;
                        return 0;
                    }
                }
                if (fmt == 10u) {
                    int16_t smp = (int16_t)readU16P((curAddr << 1) & 0x1FFFFFFFu);
                    ++curAddr;
                    return smp;
                }
                if (fmt == 25u) {
                    int16_t smp = (int16_t)((int8_t)readU8P(curAddr & 0x1FFFFFFFu) << 8);
                    ++curAddr;
                    return smp;
                }
                if (fmt == 0u) {
                    if ((curAddr & 0xFu) < 2u) {
                        predScale = readU8P(((curAddr & ~0xFu) >> 1) & 0x1FFFFFFFu);
                        curAddr = (curAddr & ~0xFu) + 2u;
                    }
                    uint8_t b = readU8P((curAddr >> 1) & 0x1FFFFFFFu);
                    int32_t nib = (curAddr & 1u) ? (int32_t)(b & 0x0Fu) : (int32_t)((b >> 4) & 0x0Fu);
                    if (nib >= 8) nib -= 16;
                    int32_t scale = 1 << (predScale & 0x0Fu);
                    int32_t pred  = (predScale >> 4) & 0x07u;
                    int32_t c1 = coefs[pred * 2], c2 = coefs[pred * 2 + 1];
                    int32_t val = nib * scale + ((0x400 + c1 * (int32_t)yn1 + c2 * (int32_t)yn2) >> 11);
                    val = std::clamp(val, -32768, 32767);
                    yn2 = yn1;
                    yn1 = (int16_t)val;
                    ++curAddr;
                    if ((curAddr & 0xFu) == 0u) {
                        predScale = readU8P((curAddr >> 1) & 0x1FFFFFFFu);
                        curAddr += 2u;
                    }
                    return (int16_t)val;
                }
                return 0;
            };

            int16_t samples[NS]{};
            bool stopped = false;
            for (int s = 0; s < NS; ++s) {
                uint32_t f = frac + ratio;
                uint32_t adv = f >> 16;
                frac = f & 0xFFFFu;
                if (adv > 16u) adv = 16u;
                for (uint32_t step = 0u; step < adv && !stopped; ++step) {
                    prevSmp = curSmp;
                    curSmp = nextSample(stopped);
                }
                if (stopped) break;
                int32_t interp = (int32_t)prevSmp + ((((int32_t)curSmp - (int32_t)prevSmp) * (int32_t)frac) >> 16);
                int32_t amp = (interp * veVol) >> 15;
                samples[s] = clampS16(amp);
                veVol += veDelta;
                if (veVol < 0) veVol = 0;
                else if (veVol > 0x8000) veVol = 0x8000;
            }

            // Low-pass a 1 polo (186 on, 188 yn1, 190 a0, 192 b0)
            if (readU16V(pb + 186u) != 0u) {
                int16_t fyn1 = (int16_t)readU16V(pb + 188u);
                uint16_t a0 = readU16V(pb + 190u);
                int16_t b0 = (int16_t)readU16V(pb + 192u);
                for (int i = 0; i < NS; ++i) {
                    fyn1 = clampS16((int32_t)(((int32_t)a0 * samples[i] + (int32_t)b0 * fyn1) >> 15));
                    samples[i] = fyn1;
                }
                writeU16V(pb + 188u, (uint16_t)fyn1);
            }

            // Biquad IIR (194 on, 196 xn1, 198 xn2, 200 yn1, 202 yn2, 204 b0..212 a2)
            if (readU16V(pb + 194u) != 0u) {
                int16_t xn1 = (int16_t)readU16V(pb + 196u);
                int16_t xn2 = (int16_t)readU16V(pb + 198u);
                int16_t byn1 = (int16_t)readU16V(pb + 200u);
                int16_t byn2 = (int16_t)readU16V(pb + 202u);
                int16_t b0 = (int16_t)readU16V(pb + 204u);
                int16_t b1 = (int16_t)readU16V(pb + 206u);
                int16_t b2 = (int16_t)readU16V(pb + 208u);
                int16_t a1 = (int16_t)readU16V(pb + 210u);
                int16_t a2 = (int16_t)readU16V(pb + 212u);
                for (int i = 0; i < NS; ++i) {
                    int16_t xn0 = samples[i];
                    int64_t tmp = (int64_t)b0 * xn0 + (int64_t)b1 * xn1 + (int64_t)b2 * xn2 +
                                  (int64_t)a1 * byn1 + (int64_t)a2 * byn2;
                    tmp <<= 2;
                    tmp += (tmp & 0x10000) ? 0x8000 : 0x7FFF; // arrotondamento CLRL
                    tmp >>= 16;
                    int16_t yn0 = clampS16((int32_t)tmp);
                    xn2 = xn1; byn2 = byn1; xn1 = xn0; byn1 = yn0;
                    samples[i] = yn0;
                }
                writeU16V(pb + 196u, (uint16_t)xn1);
                writeU16V(pb + 198u, (uint16_t)xn2);
                writeU16V(pb + 200u, (uint16_t)byn1);
                writeU16V(pb + 202u, (uint16_t)byn2);
            }

            // Mixer per-bus secondo mixer_control (u32 a 12)
            uint32_t mc = readU32V(pb + 12u);
            struct Bus { int bufIdx; uint32_t vdOff; bool on; bool ramp; uint32_t dpopOff; };
            const Bus buses[12] = {
                {0, 20, (mc & 0x00000001u) != 0, (mc & 0x00000004u) != 0, 82},
                {1, 24, (mc & 0x00000002u) != 0, (mc & 0x00000004u) != 0, 90},
                {3, 28, (mc & 0x00010000u) != 0, (mc & 0x00040000u) != 0, 84},
                {4, 32, (mc & 0x00020000u) != 0, (mc & 0x00040000u) != 0, 92},
                {6, 36, (mc & 0x00200000u) != 0, (mc & 0x00800000u) != 0, 86},
                {7, 40, (mc & 0x00400000u) != 0, (mc & 0x00800000u) != 0, 94},
                {9, 44, (mc & 0x04000000u) != 0, (mc & 0x10000000u) != 0, 88},
                {10, 48, (mc & 0x08000000u) != 0, (mc & 0x10000000u) != 0, 96},
                {2, 52, (mc & 0x00000008u) != 0, (mc & 0x00000010u) != 0, 98},
                {5, 56, (mc & 0x00080000u) != 0, (mc & 0x00100000u) != 0, 100},
                {8, 60, (mc & 0x01000000u) != 0, (mc & 0x02000000u) != 0, 102},
                {11, 64, (mc & 0x20000000u) != 0, (mc & 0x40000000u) != 0, 104},
            };
            for (const Bus& bus : buses) writeU16V(pb + bus.dpopOff, 0u);
            for (const Bus& bus : buses) {
                if (!bus.on) continue;
                uint16_t vol = readU16V(pb + bus.vdOff);
                int32_t vdelta = bus.ramp ? (int16_t)readU16V(pb + bus.vdOff + 2u) : 0;
                int16_t dpop = 0;
                for (int j = 0; j < NS; ++j) {
                    int16_t s16v = clampS16((samples[j] * (int32_t)vol) >> 15);
                    buf[bus.bufIdx][j] += s16v;
                    vol = (uint16_t)(vol + vdelta);
                    dpop = s16v;
                }
                writeU16V(pb + bus.vdOff, vol);
                writeU16V(pb + bus.dpopOff, (uint16_t)dpop);
            }

            // Voce remota (Wiimote): filtro IIR singolo, ricampionamento a 6 kHz
            if (readU16V(pb + 214u) != 0u) {
                int16_t rsamp[NS];
                std::memcpy(rsamp, samples, sizeof(rsamp));
                uint16_t ron = readU16V(pb + 276u);
                if (ron == 2u) {
                    int16_t xn1 = (int16_t)readU16V(pb + 278u);
                    int16_t xn2 = (int16_t)readU16V(pb + 280u);
                    int16_t byn1 = (int16_t)readU16V(pb + 282u);
                    int16_t byn2 = (int16_t)readU16V(pb + 284u);
                    int16_t b0 = (int16_t)readU16V(pb + 286u);
                    int16_t b1 = (int16_t)readU16V(pb + 288u);
                    int16_t b2 = (int16_t)readU16V(pb + 290u);
                    int16_t a1 = (int16_t)readU16V(pb + 292u);
                    int16_t a2 = (int16_t)readU16V(pb + 294u);
                    for (int i = 0; i < NS; ++i) {
                        int16_t xn0 = rsamp[i];
                        int64_t tmp = (int64_t)b0 * xn0 + (int64_t)b1 * xn1 + (int64_t)b2 * xn2 +
                                      (int64_t)a1 * byn1 + (int64_t)a2 * byn2;
                        tmp <<= 2;
                        tmp += (tmp & 0x10000) ? 0x8000 : 0x7FFF;
                        tmp >>= 16;
                        int16_t yn0 = clampS16((int32_t)tmp);
                        xn2 = xn1; byn2 = byn1; xn1 = xn0; byn1 = yn0;
                        rsamp[i] = yn0;
                    }
                    writeU16V(pb + 278u, (uint16_t)xn1);
                    writeU16V(pb + 280u, (uint16_t)xn2);
                    writeU16V(pb + 282u, (uint16_t)byn1);
                    writeU16V(pb + 284u, (uint16_t)byn2);
                } else if (ron != 0u) {
                    int16_t fyn1 = (int16_t)readU16V(pb + 278u);
                    uint16_t a0 = readU16V(pb + 280u);
                    int16_t b0 = (int16_t)readU16V(pb + 282u);
                    for (int i = 0; i < NS; ++i) {
                        fyn1 = clampS16((int32_t)(((int32_t)a0 * rsamp[i] + (int32_t)b0 * fyn1) >> 15));
                        rsamp[i] = fyn1;
                    }
                    writeU16V(pb + 278u, (uint16_t)fyn1);
                }

                uint32_t rfrac = readU16V(pb + 266u);
                int16_t rprev = (int16_t)readU16V(pb + 272u);
                int16_t rcur = (int16_t)readU16V(pb + 274u);
                int16_t rout[NWM]{};
                int ridx = 0;
                for (int i = 0; i < NWM; ++i) {
                    rfrac += 0x55555u;
                    uint32_t adv = rfrac >> 16;
                    rfrac &= 0xFFFFu;
                    for (uint32_t st = 0; st < adv; ++st) {
                        rprev = rcur;
                        if (ridx < NS) rcur = rsamp[ridx++];
                    }
                    rout[i] = clampS16((int32_t)rprev + ((((int32_t)rcur - rprev) * (int32_t)rfrac) >> 16));
                }
                writeU16V(pb + 266u, (uint16_t)rfrac);
                writeU16V(pb + 272u, (uint16_t)rprev);
                writeU16V(pb + 274u, (uint16_t)rcur);

                uint16_t rmc = readU16V(pb + 216u);
                for (int n = 0; n < 8; ++n) {
                    writeU16V(pb + 250u + (uint32_t)n * 2u, 0u);
                    if (((rmc >> (2 * n)) & 3u) == 0u) continue;
                    bool ramp = ((rmc >> (2 * n)) & 2u) != 0u;
                    uint32_t vdOff = 218u + (uint32_t)n * 4u;
                    uint16_t vol = readU16V(pb + vdOff);
                    int32_t vdelta = ramp ? (int16_t)readU16V(pb + vdOff + 2u) : 0;
                    int16_t dpop = 0;
                    for (int j = 0; j < NWM; ++j) {
                        int16_t s16v = clampS16((rout[j] * (int32_t)vol) >> 15);
                        buf[12 + n][j] += s16v;
                        vol = (uint16_t)(vol + vdelta);
                        dpop = s16v;
                    }
                    writeU16V(pb + vdOff, vol);
                    writeU16V(pb + 250u + (uint32_t)n * 2u, (uint16_t)dpop);
                }
            }

            writeU32V(pb + 122u, curAddr);
            writeU16V(pb + 160u, (uint16_t)((readU16V(pb + 160u) & 0xFF00u) | (predScale & 0xFFu)));
            writeU16V(pb + 162u, (uint16_t)yn1);
            writeU16V(pb + 164u, (uint16_t)yn2);
            writeU16V(pb + 170u, (uint16_t)frac);
            writeU16V(pb + 176u, (uint16_t)prevSmp);
            writeU16V(pb + 178u, (uint16_t)curSmp);
            writeU16V(pb + 106u, (uint16_t)veVol);
            static uint32_t s_axVoiceLogs = 0;
            if (s_axVoiceLogs < 4u) {
                ++s_axVoiceLogs;
                Log("[AX-VOICE #" + std::to_string(s_axVoiceLogs) + "] pb=" + HexStr(pb) +
                    " fmt=" + std::to_string(fmt) + " mc=" + HexStr(mc) +
                    " ve=" + HexStr((uint32_t)veVol) + " ratio=" + HexStr(ratio) +
                    " cur=" + HexStr(curAddr) + " end=" + HexStr(endAddr));
            }
            if (stopped) writeU16V(pb + 16u, 0u);
            ++activeVoices;
        };

        uint32_t pos = listAddr;
        for (int cmdIdx = 0; cmdIdx < 512; ++cmdIdx) {
            uint16_t op = readU16V(pos);
            pos += 2u;
            if (op == 0x000Eu) break;
            if (op == 0x0000u) {
                uint32_t a = readU32V(pos);
                pos += 4u;
                InitBuffers(a);
            } else if (op >= 0x0001u && op <= 0x0003u) {
                uint32_t a = readU32V(pos);
                pos += 4u;
                if (op == 0x0003u) {
                    for (int j = 0; j < NS; ++j) buf[0][j] += readS32At(a + (uint32_t)j * 4u);
                    for (int j = 0; j < NS; ++j) buf[1][j] -= readS32At(a + 384u + (uint32_t)j * 4u);
                } else {
                    for (int j = 0; j < NS; ++j) {
                        int32_t v = readS32At(a + (uint32_t)j * 4u);
                        if (op == 0x0001u) { buf[0][j] += v; buf[1][j] += v; }
                        else { buf[0][j] -= v; buf[1][j] += v; }
                    }
                }
            } else if (op == 0x0004u) {
                uint32_t pbAddr = readU32V(pos);
                pos += 4u;
                int guard = 0;
                while (pbAddr != 0u && guard++ < 96) {
                    uint32_t thisPb = pbAddr;
                    pbAddr = readU32V(thisPb);
                    ProcessVoice(thisPb);
                }
            } else if (op >= 0x0005u && op <= 0x0007u) {
                uint16_t vol = readU16V(pos);
                uint32_t wA = readU32V(pos + 2u);
                uint32_t rA = readU32V(pos + 6u);
                pos += 10u;
                int aux = (int)op - 5;
                int base = 3 + aux * 3;
                uint16_t ramp[NS];
                volumeRamp(axLastAuxVolumes[aux], vol, ramp, NS);
                axLastAuxVolumes[aux] = vol;
                if (wA != 0u)
                    for (int ch = 0; ch < 3; ++ch)
                        for (int j = 0; j < NS; ++j) writeS32At(wA + (uint32_t)ch * 384u + (uint32_t)j * 4u, buf[base + ch][j]);
                if (rA != 0u)
                    for (int ch = 0; ch < 3; ++ch)
                        for (int j = 0; j < NS; ++j) {
                            int32_t v = readS32At(rA + (uint32_t)ch * 384u + (uint32_t)j * 4u);
                            buf[ch][j] += (int32_t)(((int64_t)v * ramp[j]) >> 15);
                        }
            } else if (op == 0x0008u || op == 0x0009u) {
                uint16_t vol = readU16V(pos);
                uint32_t addrs[6];
                for (int k = 0; k < 6; ++k) addrs[k] = readU32V(pos + 2u + (uint32_t)k * 4u);
                pos += 26u;
                int auxL = (op == 0x0009u) ? 6 : 3;
                int auxcBuf = (op == 0x0009u) ? 8 : 10;
                int auxIdx = (int)op - 8;
                uint16_t ramp[NS];
                volumeRamp(axLastAuxVolumes[auxIdx], vol, ramp, NS);
                axLastAuxVolumes[auxIdx] = vol;
                if (addrs[0] != 0u)
                    for (int ch = 0; ch < 3; ++ch)
                        for (int j = 0; j < NS; ++j) writeS32At(addrs[0] + (uint32_t)ch * 384u + (uint32_t)j * 4u, buf[auxL + ch][j]);
                if (addrs[1] != 0u)
                    for (int j = 0; j < NS; ++j) writeS32At(addrs[1] + (uint32_t)j * 4u, buf[auxcBuf][j]);
                const int dest[4] = {0, 1, 2, 9};
                for (int mi = 0; mi < 4; ++mi) {
                    if (addrs[2 + mi] != 0u)
                        for (int j = 0; j < NS; ++j) buf[auxL][j] = readS32At(addrs[2 + mi] + (uint32_t)j * 4u);
                    for (int j = 0; j < NS; ++j)
                        buf[dest[mi]][j] += (int32_t)(((int64_t)buf[auxL][j] * ramp[j]) >> 15);
                }
            } else if (op == 0x000Au) {
                uint16_t thr = readU16V(pos);
                uint16_t frames = readU16V(pos + 2u);
                uint32_t a = readU32V(pos + 4u);
                pos += 8u;
                bool triggered = false;
                for (int j = 0; j < NS; ++j) {
                    int64_t al = buf[0][j] < 0 ? -(int64_t)buf[0][j] : buf[0][j];
                    int64_t ar = buf[1][j] < 0 ? -(int64_t)buf[1][j] : buf[1][j];
                    if (al > thr || ar > thr) { triggered = true; break; }
                }
                int64_t tableOff = -1;
                if (triggered) {
                    tableOff = (int64_t)axCompressorPos * 192;
                    axCompressorPos = frames;
                } else if (axCompressorPos != 0u) {
                    --axCompressorPos;
                    tableOff = (11 + (int64_t)axCompressorPos) * 192;
                }
                if (tableOff >= 0 && a != 0u) {
                    for (int j = 0; j < NS; ++j) {
                        uint16_t coef = readU16V(a + (uint32_t)tableOff + (uint32_t)j * 2u);
                        buf[0][j] = (int32_t)(((int64_t)buf[0][j] * coef) >> 15);
                        buf[1][j] = (int32_t)(((int64_t)buf[1][j] * coef) >> 15);
                    }
                }
            } else if (op == 0x000Bu || op == 0x000Cu) {
                uint16_t vol = readU16V(pos);
                uint32_t surroundAddr = readU32V(pos + 2u);
                uint32_t lrAddr = readU32V(pos + 6u);
                pos += 10u;
                uint16_t ramp[NS];
                volumeRamp(axLastMainVolume, vol, ramp, NS);
                axLastMainVolume = vol;
                if (surroundAddr != 0u) {
                    for (int j = 0; j < NS; ++j) writeS32At(surroundAddr + (uint32_t)j * 4u, buf[2][j]);
                    if (op == 0x000Cu)
                        for (int j = 0; j < NS; ++j) writeS32At(surroundAddr + 384u + (uint32_t)j * 4u, buf[9][j]);
                }
                if (lrAddr != 0u) {
                    for (int j = 0; j < NS; ++j) {
                        int16_t l = clampS16((int32_t)(((int64_t)buf[0][j] * ramp[j]) >> 15));
                        int16_t r = clampS16((int32_t)(((int64_t)buf[1][j] * ramp[j]) >> 15));
                        writeS16At(lrAddr + (uint32_t)j * 4u, r);      // formato AI: R,L
                        writeS16At(lrAddr + (uint32_t)j * 4u + 2u, l);
                    }
                }
            } else if (op == 0x000Du) {
                uint32_t addrs[4];
                for (int k = 0; k < 4; ++k) addrs[k] = readU32V(pos + (uint32_t)k * 4u);
                pos += 16u;
                for (int i = 0; i < 4; ++i) {
                    if (addrs[i] == 0u) continue;
                    for (int j = 0; j < NWM; ++j) writeS16At(addrs[i] + (uint32_t)j * 2u, clampS16(buf[12 + i][j]));
                }
            } else {
                break;
            }
        }
        (void)activeVoices;
    }

    WII_NOINLINE void HandleMMIO_Write(uint32_t addr, uint32_t val, uint8_t width = 4u) {
        // Traccia i registri timing VI per aspect/offset di presentazione (vedi GuestViAspect).
        switch (addr) {
            case 0xCC002000u: viVertTiming = (uint16_t)(val & 0xFFFFu); break;
            case 0xCC002004u: viHT0 = (width == 4u) ? val : ((viHT0 & 0x0000FFFFu) | ((val & 0xFFFFu) << 16)); break;
            case 0xCC002006u: viHT0 = (width == 4u) ? val : ((viHT0 & 0xFFFF0000u) | (val & 0xFFFFu)); break;
            case 0xCC002008u: viHT1 = (width == 4u) ? val : ((viHT1 & 0x0000FFFFu) | ((val & 0xFFFFu) << 16)); break;
            case 0xCC00200Au: viHT1 = (width == 4u) ? val : ((viHT1 & 0xFFFF0000u) | (val & 0xFFFFu)); break;
            case 0xCC00200Cu: viVBlankOdd = (width == 4u) ? val : ((viVBlankOdd & 0x0000FFFFu) | ((val & 0xFFFFu) << 16)); break;
            case 0xCC00200Eu: viVBlankOdd = (width == 4u) ? val : ((viVBlankOdd & 0xFFFF0000u) | (val & 0xFFFFu)); break;
            case 0xCC002010u: viVBlankEven = (width == 4u) ? val : ((viVBlankEven & 0x0000FFFFu) | ((val & 0xFFFFu) << 16)); break;
            case 0xCC002012u: viVBlankEven = (width == 4u) ? val : ((viVBlankEven & 0xFFFF0000u) | (val & 0xFFFFu)); break;
            default: break;
        }
        if (addr == 0xCC00100A) {
            gx.peStatus = (uint16_t)((gx.peStatus & ~0x0003u) | (val & 0x0003u));
            if (val & 0x04u) gx.peStatus &= ~0x0004u;
            if (val & 0x08u) gx.peStatus &= ~0x0008u;
            return;
        }
        if (addr == 0xCC00500A) {
            const uint16_t oldCsr = dspCsr;
            const uint16_t curInt = (oldCsr & 0x00A8u) & ~(uint16_t)(val & 0x00A8u);
            const bool reset = (val & 0x0001u) != 0;
            const bool piInt = (val & 0x0002u) != 0;
            const bool initBit = (val & 0x0800u) != 0;
            dspCsr = (uint16_t)((val & ~0x06ABu) | curInt);
            if (reset) {
                ResetDspOperationalState(false);
                dspIromBootPending = initBit;
            } else if (initBit && !(oldCsr & 0x0800u)) {
                dspIromBootPending = true;
            }
            if (piInt && dspTaskBooted && !dspAsndMode) {
                dspResumeArmed = true;
                dspResumeReadyTb = GetTimeBaseTicks() + 1500ULL;
            }
            if (dspCsrLogCount < 32u) {
                ++dspCsrLogCount;
                Log("[DSP] csr wr=" + HexStr((uint32_t)(val & 0xFFFFu)) + " w=" + std::to_string(width) +
                    " csr " + HexStr(oldCsr) + "->" + HexStr(dspCsr) +
                    " bootPend=" + std::to_string(dspIromBootPending ? 1 : 0));
            }
            TryPushDspBootSync();
            return;
        }
        if (addr == 0xCC005020u) {
            if (width == 4u) arDmaMm = (((val >> 16) & 0x03FFu) << 16) | (val & 0xFFE0u);
            else arDmaMm = (arDmaMm & 0xFFFFu) | ((val & 0x03FFu) << 16);
            return;
        }
        if (addr == 0xCC005022u) { arDmaMm = (arDmaMm & 0xFFFF0000u) | (val & 0xFFE0u); return; }
        if (addr == 0xCC005024u) {
            if (width == 4u) arDmaAr = (((val >> 16) & 0x03FFu) << 16) | (val & 0xFFE0u);
            else arDmaAr = (arDmaAr & 0xFFFFu) | ((val & 0x03FFu) << 16);
            return;
        }
        if (addr == 0xCC005026u) { arDmaAr = (arDmaAr & 0xFFFF0000u) | (val & 0xFFE0u); return; }
        if (addr == 0xCC005028u) {
            if (width == 4u) {
                arDmaDir = (val & 0x80000000u) != 0;
                arDmaCnt = (val & 0x03FFFFFFu) & ~0x1Fu;
                DoAramDma();
            } else {
                arDmaDir = (val & 0x8000u) != 0;
                arDmaCnt = (arDmaCnt & 0xFFFFu) | ((val & 0x03FFu) << 16);
            }
            return;
        }
        if (addr == 0xCC00502Au) {
            arDmaCnt = (arDmaCnt & 0xFFFF0000u) | (val & 0xFFE0u);
            DoAramDma();
            return;
        }
        if (addr == 0xCC005004 || addr == 0xCC005000 || addr == 0xCC005002) {
            if (addr == 0xCC005004) return;
            auto HandleMailWord = [&](uint32_t w) {
                if (dspMailLogCount < 96u) {
                    ++dspMailLogCount;
                    Log("[DSP] mail in " + HexStr(w) + " booted=" + std::to_string(dspTaskBooted ? 1 : 0) +
                        " asnd=" + std::to_string(dspAsndMode ? 1 : 0) +
                        " expectVect=" + std::to_string(dspAsndExpectVect ? 1 : 0));
                }
                if (dspAsndExpectVect) {
                    dspAsndExpectVect = false;
                    dspAsndVectPhys = w;
                    return;
                }
                if ((w >> 16) == 0xCDD1u) return;
                if ((w & 0xFFFFu) == 0x0123u) {
                    dspAsndMode = true;
                    dspAsndExpectVect = true;
                    dspResumeArmed = false;
                    dspAxCmdListNext = false;
                    dspInitMailArmed = false;
                    ++dspAsndCmdCount;
                    return;
                }
                if (w == 0x80F3A001u) {
                    dspTaskBooted = false;
                    dspBootExpectVec = false;
                    dspAsndMode = false;
                    dspAxCmdListNext = false;
                    dspInitMailArmed = false;
                    dspResumeArmed = false;
                    dspAsndReplies.clear();
                    dspAsndExpectVect = false;
                    return;
                }
                if (dspAsndMode) {
                    ProcessAsndCommand((uint16_t)(w & 0xFFFFu));
                    return;
                }
                if (!dspTaskBooted) {
                    if (dspBootExpectVec) {
                        dspBootExpectVec = false;
                        dspTaskBooted = true;
                        dspInitMailArmed = true;
                        dspInitReadyTb = GetTimeBaseTicks() + 4000ULL;
                        dspOutMails.erase(std::remove(dspOutMails.begin(), dspOutMails.end(), 0x8071FEEDu),
                                          dspOutMails.end());
                    } else if (w == 0x80F3D001u || w == 0x80F4D001u) {
                        dspBootExpectVec = true;
                    }
                    return;
                }
                if (dspAxCmdListNext) {
                    dspAxCmdListNext = false;
                    ProcessAxCommandList(w);
                    dspResumeArmed = true;
                    dspResumeReadyTb = GetTimeBaseTicks() + 1500ULL;
                    ++dspAxResumeCount;
                } else if ((w & 0xFFFF0000u) == 0xBABE0000u) {
                    dspAxCmdListNext = true;
                }
            };
            if (addr == 0xCC005000) {
                if (width == 4u || val > 0xFFFFu) HandleMailWord(val);
                else dspInHi = (uint16_t)val;
            } else {
                HandleMailWord(((uint32_t)dspInHi << 16) | (val & 0xFFFFu));
            }
            return;
        }
        if (HwIrqEnabled() && addr == 0xCC005036u) {
            mmioStore[0x5036u >> 1] = (uint16_t)val;
            if (val & 0x8000u) {
                uint32_t dmaLen = (val & 0x7FFFu) << 5;
                uint64_t ticks = std::max<uint64_t>(45000ULL, (uint64_t)dmaLen * ((AiSampleRate() >= 48000u) ? 316ULL : 474ULL));
                aiDmaPeriodTb = ticks;
                if (!aiDmaArmed) {
                    aiDmaArmed = true;
                    aiDmaStartTb = GetTimeBaseTicks();
                    aiDmaReadyTb = aiDmaStartTb + ticks;
                }
            } else {
                aiDmaArmed = false;
            }
            return;
        }
        // 1. WGPIPE: invio diretto di dati grafici al command processor
        if ((addr & 0xFFFFFF80u) == 0xCC008000u) {
            HandleWgPipeWrite(4u, val);
            return;
        }

        // CP Control / Clear / FIFO Registers (0xCC000002..0xCC00003E)
        if (addr == 0xCC000002u) {
            cpCr = (uint16_t)val;
            mmioStore[0x0002u >> 1] = cpCr;
            if (!(cpCr & 0x0002u)) {
                cpSr &= ~0x0010u;
                cpBpArmed = false;
            } else if (disc.isOpen) {
                DrainSplitCpFifo();
                uint32_t rptr = GetCp32(0x38u) & 0x1FFFFFFFu;
                uint32_t brk  = GetCp32(0x3Cu) & 0x1FFFFFFFu;
                if ((cpCr & 0x0002u) && !(cpSr & 0x0010u) && !cpBpArmed && rptr == brk) {
                    cpBpArmed = true;
                    cpBpReadyTb = GetTimeBaseTicks() + 12000ULL;
                }
            }
            return;
        }
        if (addr == 0xCC000004u) {
            if (val & 0x0001u) cpSr &= ~0x0001u;
            if (val & 0x0002u) cpSr &= ~0x0002u;
            mmioStore[0x0004u >> 1] = (uint16_t)val;
            return;
        }
        if (disc.isOpen && addr >= 0xCC000020u && addr <= 0xCC00003Eu) {
            mmioStore[(addr & 0xFFFFu) >> 1] = val & 0xFFFFu;
            if (addr <= 0xCC000026u) RefreshWgPipeMode();
            DrainSplitCpFifo();
            if ((addr == 0xCC00003Cu || addr == 0xCC00003Eu) && (cpCr & 0x0002u) && !(cpSr & 0x0010u) && !cpBpArmed) {
                uint32_t rptr = GetCp32(0x38u) & 0x1FFFFFFFu;
                uint32_t brk  = GetCp32(0x3Cu) & 0x1FFFFFFFu;
                if (rptr == brk) {
                    cpBpArmed = true;
                    cpBpReadyTb = GetTimeBaseTicks() + 12000ULL;
                }
            }
            return;
        }

        // PI Interrupt Cause / Mask & PI CPU FIFO (0xCC003000..0xCC003016)
        if (addr == 0xCC003000) {
            piIntSr &= ~val;
            return;
        }
        if (addr == 0xCC003004) {
            piIntMr = val;
            return;
        }
        if (addr == 0xCC003014u) {
            mmioStore[0x3014u >> 1] = val;
            piCpWrtExact = val & 0x1FFFFFFFu;
            wparCount = 0u;
            return;
        }
        // Hollywood PPCIRQFLAG / PPCIRQMASK (0xCD000030 / 0xCD000034)
        if (addr == 0xCD000030 || addr == 0xCD800030) {
            hwIrqFlag &= ~val;
            if (((ipcCtrl & 0x14u) == 0x14u) || ((ipcCtrl & 0x22u) == 0x22u)) {
                hwIrqFlag |= 0x40000000u;
            }
            if ((hwIrqFlag & hwIrqMask) == 0) piIntSr &= ~0x00004000u;
            else piIntSr |= 0x00004000u;
            return;
        }
        if (addr == 0xCD000034 || addr == 0xCD800034) {
            hwIrqMask = val;
            if ((hwIrqFlag & hwIrqMask) != 0) piIntSr |= 0x00004000u;
            return;
        }

        // 2. Audio Interface Registers (0xCD006C00..0C su Wii, sempre AI anche in modalita DOL) e Hollywood Mailbox IPC
        if ((addr & 0xFFFFFFF0u) == 0xCD006C00u) {
            if (addr == 0xCD006C00u) {
                if (val & 0x08u) aiCtrl &= ~0x08u;
                if (val & 0x20u) aiSampleCnt = 0;
                aiCtrl = (val & ~0x28u) | (aiCtrl & 0x08u);
                if ((aiCtrl & 0x0Cu) == 0x0Cu) piIntSr |= 0x00000020u;
                else piIntSr &= ~0x00000020u;
            } else if (addr == 0xCD006C04u) {
                aiVol = val;
            } else if (addr == 0xCD006C0Cu) {
                aiItTarget = val;
            }
            return;
        }
        if (addr == 0xCD000000 || addr == 0xCD800000) {
            ipcPpcMsg = val;
            return;
        }
        if (addr == 0xCD000004 || addr == 0xCD800004) {
            static int s_ipcTraceCount = 0;
            bool traceIpc = (s_ipcTraceCount < 500);
            uint32_t traceOldCtrl = ipcCtrl;
            uint32_t traceMsg = ipcPpcMsg;
            if (traceIpc) {
                ++s_ipcTraceCount;
                Log("[IPCTRACE] write reg1 val=" + HexStr(val) + " ctrl=" + HexStr(traceOldCtrl) +
                    " msg=" + HexStr(traceMsg) + " pend=" + std::to_string(pendingIpcReplies.size()));
            }
            uint32_t nextCtrl = ipcCtrl;
            nextCtrl = (nextCtrl & ~0x30u) | (val & 0x30u); // preserva IY1 (0x10) e IY2 (0x20)
            if (val & 0x02u) nextCtrl &= ~0x02u;             // Y2 clear on write 1
            if (val & 0x04u) nextCtrl &= ~0x04u;             // Y1 clear on write 1
            if (val & 0x08u) nextCtrl &= ~0x01u;             // X2 clear X1
            auto FlushIpcQueue = [&]() {
                if ((ipcCtrl & 0x04u) == 0 && !pendingIpcReplies.empty()) {
                    uint32_t replyAddr = pendingIpcReplies.front();
                    pendingIpcReplies.pop_front();
                    ipcArmMsg = replyAddr;
                    if (s_ipcTraceCount <= 500) Log("[IPCTRACE] arm reply=" + HexStr(replyAddr) + " ctrl=" + HexStr(ipcCtrl));
                    ipcCtrl |= 0x04u;
                    if (ipcCtrl & 0x30u) {
                        hwIrqFlag |= 0x40000000u;
                        if (hwIrqMask & 0x40000000u) piIntSr |= 0x00004000u;
                    }
                }
            };
            if ((val & 0x01u) && ipcPpcMsg != 0) {
                bool readyNow = true;
                std::vector<uint32_t> extraReady;
                readyNow = ios.ProcessRequest(mem1, MEM1_SIZE, mem2, MEM2_SIZE, ipcPpcMsg, &extraReady);
                ipcProcessedMsg = ipcPpcMsg;
                uint32_t ipcCmd = Read32(ipcPpcMsg);
                if (s_ipcTraceCount <= 500) {
                    Log("[IPCTRACE] proc msg=" + HexStr(ipcPpcMsg) + " cmd=" + std::to_string(ipcCmd) +
                        " fd=" + std::to_string((int32_t)Read32(ipcPpcMsg + 8)) +
                        " arg=" + HexStr(Read32(ipcPpcMsg + 12)) +
                        " ret=" + std::to_string((int32_t)Read32(ipcPpcMsg + 4)) +
                        " ready=" + std::to_string(readyNow ? 1 : 0) +
                        " extra=" + std::to_string(extraReady.size()));
                }
                int32_t  ipcRet = (int32_t)Read32(ipcPpcMsg + 4);
                uint32_t ipcFd  = Read32(ipcPpcMsg + 8);
                uint32_t ipcArg = Read32(ipcPpcMsg + 12);
                std::string extra;
                if (ipcCmd == 1 && ipcArg != 0) {
                    for (int k = 0; k < 48; ++k) {
                        uint8_t ch = Read8(ipcArg + k);
                        if (ch == 0) break;
                        extra.push_back((ch >= 0x20 && ch < 0x7F) ? (char)ch : '?');
                    }
                    if (extra == "/dev/di" && ipcRet >= 0) diFd = ipcRet;
                } else if (ipcCmd == 7) {
                    uint32_t inCnt = Read32(ipcPpcMsg + 16), outCnt = Read32(ipcPpcMsg + 20);
                    extra = " in=" + std::to_string(inCnt) + " out=" + std::to_string(outCnt) +
                            (readyNow ? "" : " DEFERRED");
                }
                bool deferDi = (disc.isOpen && ipcCmd == 6 && (int32_t)ipcFd == diFd && diFd >= 0 &&
                                (ipcArg == 0x71u || ipcArg == 0x8Du || ipcArg == 0x70u));
                nextCtrl = (nextCtrl & ~0x01u) | 0x02u;      // imposta Y2 (ACK X1)
                ipcCtrl = nextCtrl;
                if (readyNow) {
                    if (deferDi) {
                        delayedIpcReplies.push_back({ ipcPpcMsg, GetTimeBaseTicks() + 12000ULL });
                    } else {
                        pendingIpcReplies.push_back(ipcPpcMsg);
                    }
                }
                for (uint32_t r : extraReady) {
                    if (r != 0) pendingIpcReplies.push_back(r);
                }
                FlushIpcQueue();
                if ((ipcCtrl & 0x02u) && (ipcCtrl & 0x20u)) {
                    hwIrqFlag |= 0x40000000u;            // ACK Y2 IRQ
                    if (hwIrqMask & 0x40000000u) piIntSr |= 0x00004000u;
                }
                static int s_ipcLogCount = 0;
                static int s_ipcOpenLogCount = 0;
                static int s_diReadLogCount = 0;
                bool logOpen = (ipcCmd == 1 && s_ipcOpenLogCount < 64);
                bool logDi = ((int32_t)ipcFd == diFd && diFd >= 0 && (ipcCmd == 6 || ipcCmd == 7) && s_diReadLogCount < 24);
                if (s_ipcLogCount < 64 || logOpen || logDi) {
                    if (s_ipcLogCount < 64) ++s_ipcLogCount;
                    if (logOpen) ++s_ipcOpenLogCount;
                    if (logDi) {
                        ++s_diReadLogCount;
                        if (ipcCmd == 6 && (ipcArg == 0x71u || ipcArg == 0x8Du)) {
                            uint32_t inPtr = Read32(ipcPpcMsg + 16);
                            uint32_t rdLen = inPtr ? Read32(inPtr + 4u) : 0u;
                            uint64_t rdOff = inPtr ? ((uint64_t)Read32(inPtr + 8u) << 2) : 0ULL;
                            extra += " diRead off=" + HexStr((uint32_t)(rdOff >> 32)) + ":" + HexStr((uint32_t)rdOff) +
                                     " len=" + HexStr(rdLen);
                        }
                    }
                    Log("[IPC] req=" + HexStr(ipcPpcMsg) + " cmd=" + std::to_string(ipcCmd) +
                        " fd=" + std::to_string((int32_t)ipcFd) + " arg=" + HexStr(ipcArg) +
                        " ret=" + std::to_string(ipcRet) + (extra.empty() ? "" : (" [" + extra + "]")));
                }
                if (auto bt = ios.GetUsbBt()) {
                    while (!bt->debugLogs.empty()) {
                        Log(bt->debugLogs.front());
                        bt->debugLogs.erase(bt->debugLogs.begin());
                    }
                }
                return;
            }
            ipcCtrl = nextCtrl;
            FlushIpcQueue();
            return;
        }

        // 2a. VI Display Control (0xCC002002): FMT -> refresh/altezza XFB, NIN -> interlace
        if (addr == 0xCC002002) {
            viDisplayControl = (uint16_t)val;
            viConfigured = true;
            mmioStore[0x2002 >> 1] = viDisplayControl;
            const uint32_t fmt = (viDisplayControl >> 8) & 0x3u;
            viRefreshHz = (fmt == 1u) ? 50u : 60u;
            viBeamLines = (fmt == 1u) ? 625u : 525u;
            xfbHeight = (fmt == 1u) ? 576u : 480u;
            return;
        }

        // 2b. VI Horizontal Scaling Width (aggiorna larghezza XFB se valida)
        if (addr == 0xCC002048) {
            mmioStore[0x2048 >> 1] = (uint16_t)val;
            uint32_t w = (val & 0xFFu) * 16u;
            if (w >= 320 && w <= 720) xfbWidth = w;
            return;
        }

        // 3. VI Top / Bottom Framebuffer Address (TFBL 0xCC00201C / BFBL 0xCC002024)
        //    Registro a 32 bit: [hi16 @+0][lo16 @+2]. hi: bit 0-7 = FBB[23:16], bit 8-11 = XOFF, bit 12 = POFF.
        //    Con POFF=1 l'indirizzo e' FBB << 5, altrimenti FBB e' l'indirizzo diretto.
        if (addr == 0xCC00201C || addr == 0xCC00201E || addr == 0xCC002024 || addr == 0xCC002026) {
            const bool isTop = (addr == 0xCC00201C || addr == 0xCC00201E);
            const uint32_t base = isTop ? 0x201C : 0x2024;
            if ((addr == 0xCC00201C || addr == 0xCC002024) && val > 0xFFFF) {
                // scrittura a 32 bit: spezza in due meta' da 16 bit
                mmioStore[base >> 1]       = (uint16_t)(val >> 16);
                mmioStore[(base + 2) >> 1] = (uint16_t)(val & 0xFFFF);
            } else {
                mmioStore[(addr & 0xFFFF) >> 1] = (uint16_t)val;
            }
            // Decodifica su scrittura 32-bit o scrittura di una meta' se entrambe sono coerenti
            const bool isLoHalf = isTop ? (addr == 0xCC00201E) : (addr == 0xCC002026);
            if (isLoHalf || val > 0xFFFF || (mmioStore[(base + 2) >> 1] & 0xFFFFu) != 0) {
                uint32_t hi = mmioStore[base >> 1] & 0xFFFFu;
                uint32_t lo = mmioStore[(base + 2) >> 1] & 0xFFFFu;
                uint32_t fbb = ((hi & 0x00FFu) << 16) | lo;
                uint32_t decoded = (hi & 0x1000u) ? (fbb << 5) : fbb;
                if (isTop) {
                    viTopFb = decoded;
                    SetXfbAddress(decoded, "registro VI");
                } else {
                    viBottomFb = decoded;
                }
            }
            return;
        }

        // 4. Serial Interface (0xCC006400 / 0xCD006400)
        if ((addr & 0xFE00FF00u) == 0xCC006400u) {
            HandleSiWrite(addr, val, width);
            return;
        }

        mmioStore[(addr & 0xFFFF) >> 1] = val;
        if (addr >= 0xCC00300Cu && addr <= 0xCC003012u) RefreshWgPipeMode();
    }

    // ================= ESECUZIONE NATIVA & FALLBACK CPU =================
    struct SmallCallStack {
        // FIFA 15 legitimately nests >180 interpreted frames around scene loading.
        // 1024 covers it with room to spare while still bounding runaway recursion.
        static constexpr size_t CAPACITY = 1024;
        uint32_t data[CAPACITY];
        size_t   cnt = 0;
        bool empty() const { return cnt == 0; }
        size_t size() const { return cnt; }
        uint32_t back() const { return data[cnt - 1]; }
        void push_back(uint32_t v) {
            if (cnt < CAPACITY) data[cnt++] = v;
        }
        void pop_back() {
            if (cnt > 0) --cnt;
        }
        void resize(size_t n) {
            if (n < cnt) cnt = n;
        }
        void clear() {
            cnt = 0;
        }
        uint32_t operator[](size_t i) const { return data[i]; }
    };
    bool Step(PPCContext* ctx, bool* outReturned = nullptr, SmallCallStack* interpCallStack = nullptr,
              bool* outBranched = nullptr, uint32_t preInstr = 0, bool hasPreInstr = false);

    void Execute(PPCContext* ctx, uint32_t startAddr, uint64_t maxInstructions = 0) {
        ctx->pc = startAddr;
        uint64_t count = 0;
        while (ctx->pc != 0) {
            bool returned = false;
            if (!Step(ctx, &returned, nullptr)) break;
            if (returned && count > 0) break;
            count++;
            if (maxInstructions && count >= maxInstructions) break;
        }
    }

    inline void Call(uint32_t targetAddress, PPCContext* ctx) {
        DispatchIndirectBranch(ctx, targetAddress);
    }

    static inline bool IsValidCodeTarget(uint32_t targetAddress) {
        if ((targetAddress & 3u) != 0) return false;
        return (targetAddress >= 0x00000100u && targetAddress < 0x01800000u) ||
               (targetAddress >= 0x80000100u && targetAddress < 0x88000000u) ||
               (targetAddress >= 0x10000000u && targetAddress < 0x13400000u) ||
               (targetAddress >= 0x90000000u && targetAddress < 0x93400000u);
    }

    inline void DispatchIndirectBranch(PPCContext* ctx, uint32_t targetAddress) {
        ++g_Prof.dispCalls;
        if (targetAddress == MAGIC_IRQ_RETURN) {
            ctx->pc = MAGIC_IRQ_RETURN;
            return;
        }
        // libogc tuxedo: SPRG2 = KThread* del thread corrente. Sincronizza il thread attivo
        // a ogni dispatch: tra un dispatch e il successivo in rfi lo SPRG2 non cambia, quindi
        // PPC_HandleRfi puo' rilevare il cambio thread confrontandolo col valore host.
        if (uint32_t curThread = ctx->sprg[2]) activeGuestThread = curThread;
        // Sonde mirate su entry KTickTaskRun/KTickTaskReschedule (tick task list).
        if (targetAddress == 0x800A6A48u || targetAddress == 0x800A6B90u || targetAddress == 0x800A6B98u) {
            static int s_ktickDbg = 0;
            if (s_ktickDbg < 256) {
                ++s_ktickDbg;
                const uint32_t sft = Read32(0x801B57ECu);
                std::string s = "[KTICK] dispatch target=" + HexStr(targetAddress) +
                    " pc=" + HexStr(ctx->pc) + " lr=" + HexStr(ctx->lr) +
                    " r3=" + HexStr(ctx->r[3]) + " r4=" + HexStr(ctx->r[4]) +
                    " r13=" + HexStr(ctx->r[13]) + " sprg2=" + HexStr(ctx->sprg[2]) +
                    " activeTh=" + HexStr(activeGuestThread) + " s_firstTask=" + HexStr(sft);
                if (sft >= 0x80000000u && (sft - 0x80000000u) + 0x30u < MEM1_SIZE) {
                    s += " | task[0] next=" + HexStr(Read32(sft + 0)) +
                        " fn=" + HexStr(Read32(sft + 4)) +
                        " target=" + HexStr(Read32(sft + 8)) +
                        " period=" + HexStr(Read32(sft + 12));
                    uint32_t nxt = Read32(sft + 0);
                    if (nxt >= 0x80000000u && (nxt - 0x80000000u) + 0x30u < MEM1_SIZE) {
                        s += " -> task[1] next=" + HexStr(Read32(nxt + 0)) +
                            " fn=" + HexStr(Read32(nxt + 4)) +
                            " target=" + HexStr(Read32(nxt + 8)) +
                            " period=" + HexStr(Read32(nxt + 12));
                    }
                }
                Log(s);
            }
        }
        // Diagnostica temporanea: fast path di LWP_ThreadSleep (thequeue==0 oppure -1).
        if (targetAddress >= 0x800A76A4u && targetAddress <= 0x800A76A8u) {
            static int s_lwp63Logs = 0;
            if (s_lwp63Logs < 64) {
                ++s_lwp63Logs;
                Log("[LWP63] target=" + HexStr(targetAddress) + " from=" + HexStr(ctx->pc) +
                    " lr=" + HexStr(ctx->lr) + " r3=" + HexStr(ctx->r[3]) +
                    " r1=" + HexStr(ctx->r[1]) + " msr=" + HexStr(ctx->msr) +
                    " thr=" + HexStr(activeGuestThread) + " isGameCtx=" + (ctx == &g_GameContext ? "1" : "0") +
                    " r2=" + HexStr(ctx->r[2]) + " r13=" + HexStr(ctx->r[13]) +
                    " r30=" + HexStr(ctx->r[30]) + " r31=" + HexStr(ctx->r[31]) +
                    " sprg2=" + HexStr(ctx->sprg[2]) + " cr=" + HexStr(ctx->cr) +
                    " srr0=" + HexStr(ctx->srr0) + " srr1=" + HexStr(ctx->srr1) +
                    " vq=" + HexStr(Read32(0x801B5834u)) +
                    " rc=" + HexStr(Read32(0x801B583Cu)) +
                    " qu=" + HexStr(Read32(0x801B57F0u)) + ":" + HexStr(Read32(0x801B57F4u)));
            }
        }
        bool isMem1Phys = (targetAddress >= 0x00000100u && targetAddress < 0x01800000u);
        bool isMem1Virt = (targetAddress >= 0x80000100u && targetAddress < 0x88000000u);
        bool isMem2Phys = (targetAddress >= 0x10000000u && targetAddress < 0x13400000u);
        bool isMem2Virt = (targetAddress >= 0x90000000u && targetAddress < 0x93400000u);
        if ((!isMem1Phys && !isMem1Virt && !isMem2Phys && !isMem2Virt) || (targetAddress & 3u) != 0) {
            static uint32_t s_badBranchLogs = 0;
            if (s_badBranchLogs < 16) {
                ++s_badBranchLogs;
                Log("[WARN] Branch indiretto non valido: target=" + HexStr(targetAddress) +
                    " LR=" + HexStr(ctx->lr) + " r3=" + HexStr(ctx->r[3]) +
                    " r4=" + HexStr(ctx->r[4]) + " r30=" + HexStr(ctx->r[30]) +
                    " r31=" + HexStr(ctx->r[31]));
            }
            return;
        }
        if (isMem1Phys || isMem1Virt) {
            uint32_t idx = (targetAddress & (MEM1_SIZE - 1)) >> 2;
            if (idx < (MEM1_SIZE / 4)) {
                auto func = dispatchTable[idx];
                if (func) {
                    uint64_t ds0 = ProfCyc(), dg0 = g_Prof.cycGxProc, dw0 = g_Prof.cycWgPipe;
                    func(ctx);
                    uint64_t dt = ProfCyc() - ds0;
                    uint64_t sub = (g_Prof.cycGxProc - dg0) + (g_Prof.cycWgPipe - dw0);
                    g_Prof.cycDispStat += (dt > sub) ? (dt - sub) : 0ULL;
                    return;
                }
            }
        } else {
            static uint32_t s_mem2CallLogs = 0;
            if (s_mem2CallLogs < 16) {
                ++s_mem2CallLogs;
                Log("[MEM2-CALL] target=" + HexStr(targetAddress) + " LR=" + HexStr(ctx->lr) +
                    " r3=" + HexStr(ctx->r[3]) + " r4=" + HexStr(ctx->r[4]));
            }
        }
        ++g_Prof.dispLoopCalls;
        ctx->pc = targetAddress;
        SmallCallStack interpCallStack;
        uint32_t cachedPage = ~0u;
        const uint8_t* cachedPagePtr = nullptr;
        auto unwindCallStack = [&](uint32_t targetPc) -> bool {
            if (interpCallStack.empty() || targetPc == MAGIC_IRQ_RETURN) return false;
            if (targetPc == interpCallStack.back()) { interpCallStack.pop_back(); return true; }
            for (size_t k = interpCallStack.size(); k > 0; --k) {
                if (interpCallStack[k - 1] == targetPc) { interpCallStack.resize(k - 1); return true; }
            }
            return false;
        };
        while (ctx->pc != 0 && ctx->pc != MAGIC_IRQ_RETURN) {
            if (ctx->pc >= 0x800A7668u && ctx->pc <= 0x800A76ACu) {
                static int s_trace76 = 0;
                if (s_trace76 < 40) {
                    ++s_trace76;
                    Log("[TRACE76] interp pc=" + HexStr(ctx->pc) + " lr=" + HexStr(ctx->lr) +
                        " r1=" + HexStr(ctx->r[1]) + " r3=" + HexStr(ctx->r[3]) +
                        " depth=" + std::to_string(interpCallStack.size()) +
                        " th=" + HexStr(activeGuestThread));
                }
            }
            if (interpCallStack.size() >= 90 && interpCallStack.size() <= 91) {
                Log("[CALL-STACK] size=" + std::to_string(interpCallStack.size()) + " pc=" + HexStr(ctx->pc) +
                    " lr=" + HexStr(ctx->lr));
            }
            if (interpCallStack.size() >= 150 && interpCallStack.size() <= 151) {
                Log("[CALL-STACK] size=" + std::to_string(interpCallStack.size()) + " pc=" + HexStr(ctx->pc) +
                    " lr=" + HexStr(ctx->lr) +
                    " top=" + HexStr(interpCallStack.back()));
            }
            if (interpCallStack.size() >= SmallCallStack::CAPACITY) {
                Log("[RSO] Call stack pieno (depth=" + std::to_string(interpCallStack.size()) + " pc=" + HexStr(ctx->pc) +
                    " lr=" + HexStr(ctx->lr) + " sp=" + HexStr(ctx->r[1]) +
                    " top=" + HexStr(interpCallStack.back()) + "): stack azzerato, esecuzione prosegue");
                interpCallStack.clear();
            }
            if (HwIrqEnabled() && !deliveringIrq && (ctx->msr & 0x8000u) && ((++pollCounter & 0x3FFu) == 0u)) {
                CheckPendingInterrupts(ctx);
                if (rfiUnwind || ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) return;
            }
            uint32_t page = ctx->pc & ~0xFFFu;
            if (page != cachedPage) {
                cachedPage = page;
                if (page >= 0x80000000u && page < 0x88000000u) {
                    cachedPagePtr = mem1 + (page - 0x80000000u);
                } else if (page >= 0x90000000u && page < 0x93400000u) {
                    cachedPagePtr = mem2 + (page - 0x90000000u);
                } else if (page < 0x01800000u) {
                    cachedPagePtr = mem1 + page;
                } else if (page >= 0x10000000u && page < 0x13400000u) {
                    cachedPagePtr = mem2 + (page - 0x10000000u);
                } else {
                    cachedPagePtr = nullptr;
                }
            }
            uint32_t instr = cachedPagePtr
                ? WII_BYTESWAP32(*reinterpret_cast<const uint32_t*>(cachedPagePtr + (ctx->pc & 0xFFFu)))
                : Read32(ctx->pc);

            bool returned = false;
            bool branched = false;
            ++g_Prof.stepCalls;
            ++g_Prof.interpSteps;
            uint32_t opTop = (instr >> 26) & 63u;
            ++g_Prof.stepOpCounts[opTop];
            if (opTop == 31u) ++g_Prof.xo31Counts[(instr >> 1) & 0x3FFu];
            else if (opTop == 63u) ++g_Prof.xo63Counts[(instr >> 1) & 0x3FFu];
            uint64_t sc0 = ProfCyc();
            bool ok = Step(ctx, &returned, &interpCallStack, &branched, instr, true);
            g_Prof.cycStep += ProfCyc() - sc0;
            if (!ok) break;
            if (rfiUnwind) return;
            if (returned) {
                if (ctx->pc != MAGIC_IRQ_RETURN && !interpCallStack.empty()) {
                    unwindCallStack(ctx->pc);
                } else {
                    return;
                }
            }
            if (branched && ctx->pc != 0 && ctx->pc != MAGIC_IRQ_RETURN) {
                uint8_t curTop = (ctx->pc >> 24) & 0xF8;
                if (IsValidCodeTarget(ctx->pc) && (curTop == 0x80 || curTop == 0x00 || curTop == 0xC0 || curTop == 0xE0)) {
                    uint32_t curIdx = (ctx->pc & (MEM1_SIZE - 1)) >> 2;
                    if (curIdx < (MEM1_SIZE / 4) && dispatchTable[curIdx]) {
                        uint32_t retPc = ctx->lr;
                        dispatchTable[curIdx](ctx);
                        if (rfiUnwind) return;
                        ctx->pc = retPc;
                        if (!interpCallStack.empty()) {
                            unwindCallStack(ctx->pc);
                            continue;
                        }
                        return;
                    }
                }
            }
        }
    }

    WII_NOINLINE void CheckPendingInterrupts(PPCContext* ctx);

    // Ciclo infinito del guest (`b .`, tipico del thread idle): pompa gli IRQ e cede la
    // CPU. Ritorna true quando il contesto e' cambiato e il chiamante deve fare `return`.
    bool GuestSelfLoopYield(PPCContext* ctx, uint32_t pc);
};

inline uint32_t NativeWiiRuntime::Read32Slow(uint32_t addr) {
    if ((addr & 0xFE000000u) == 0xCC000000u) return HandleMMIO_Read(addr, 4u);
    uint8_t top = (addr >> 24) & 0xF8;
    if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
        return WII_BYTESWAP32(*reinterpret_cast<uint32_t*>(mem1 + (addr & (MEM1_SIZE - 1))));
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
        return WII_BYTESWAP32(*reinterpret_cast<uint32_t*>(mem2 + (addr & (MEM2_SIZE - 1))));
    }
    return 0;
}

inline void NativeWiiRuntime::Write32Slow(uint32_t addr, uint32_t val) {
    if ((addr & 0xFFFFFF80u) == 0xCC008000u) { HandleWgPipeWrite(4u, val); return; }
    if ((addr & 0xFE000000u) == 0xCC000000u) { HandleMMIO_Write(addr, val, 4u); return; }
    uint8_t top = (addr >> 24) & 0xF8;
    if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
        uint32_t offset = addr & (MEM1_SIZE - 1);
        if (offset == 0x000000E4u) MaybeBootstrapBootFiber(val);
        *reinterpret_cast<uint32_t*>(mem1 + offset) = WII_BYTESWAP32(val);
        jit.InvalidateMem1OffsetFast(offset);
        return;
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
        uint32_t offset = addr & (MEM2_SIZE - 1);
        *reinterpret_cast<uint32_t*>(mem2 + offset) = WII_BYTESWAP32(val);
        jit.InvalidateMem2OffsetFast(offset);
        return;
    }
}

inline uint16_t NativeWiiRuntime::Read16Slow(uint32_t addr) {
    if ((addr & 0xFE000000u) == 0xCC000000u) return (uint16_t)HandleMMIO_Read(addr, 2u);
    uint8_t top = (addr >> 24) & 0xF8;
    if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
        return WII_BYTESWAP16(*reinterpret_cast<uint16_t*>(mem1 + (addr & (MEM1_SIZE - 1))));
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
        return WII_BYTESWAP16(*reinterpret_cast<uint16_t*>(mem2 + (addr & (MEM2_SIZE - 1))));
    }
    return 0;
}

inline void NativeWiiRuntime::Write16Slow(uint32_t addr, uint16_t val) {
    if ((addr & 0xFFFFFF80u) == 0xCC008000u) { HandleWgPipeWrite(2u, val); return; }
    if ((addr & 0xFE000000u) == 0xCC000000u) { HandleMMIO_Write(addr, val, 2u); return; }
    uint8_t top = (addr >> 24) & 0xF8;
    if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
        uint32_t offset = addr & (MEM1_SIZE - 1);
        *reinterpret_cast<uint16_t*>(mem1 + offset) = WII_BYTESWAP16(val);
        jit.InvalidateMem1OffsetFast(offset);
        return;
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
        uint32_t offset = addr & (MEM2_SIZE - 1);
        *reinterpret_cast<uint16_t*>(mem2 + offset) = WII_BYTESWAP16(val);
        jit.InvalidateMem2OffsetFast(offset);
        return;
    }
}

inline uint8_t NativeWiiRuntime::Read8Slow(uint32_t addr) {
    if ((addr & 0xFE000000u) == 0xCC000000u) return (uint8_t)HandleMMIO_Read(addr, 1u);
    uint8_t top = (addr >> 24) & 0xF8;
    if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
        return mem1[addr & (MEM1_SIZE - 1)];
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
        return mem2[addr & (MEM2_SIZE - 1)];
    }
    return 0;
}

inline void NativeWiiRuntime::Write8Slow(uint32_t addr, uint8_t val) {
    if ((addr & 0xFFFFFF80u) == 0xCC008000u) { HandleWgPipeWrite(1u, val); return; }
    if ((addr & 0xFE000000u) == 0xCC000000u) { HandleMMIO_Write(addr, val, 1u); return; }
    uint8_t top = (addr >> 24) & 0xF8;
    if (top == 0x00 || top == 0x80 || top == 0xC0 || top == 0xE0) {
        uint32_t offset = addr & (MEM1_SIZE - 1);
        mem1[offset] = val;
        jit.InvalidateMem1OffsetFast(offset);
        return;
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x90 || top2 == 0xD0 || top2 == 0x10) {
        uint32_t offset = addr & (MEM2_SIZE - 1);
        mem2[offset] = val;
        jit.InvalidateMem2OffsetFast(offset);
        return;
    }
}

extern NativeWiiRuntime g_Memory;
extern PPCContext g_GameContext;

inline void NativeWiiRuntime::WatchWrite(uint32_t addr, uint32_t val, int width) {
    uint32_t base = addr & ~3u;
    for (int i = 0; i < watchAddrCount; ++i) {
        if (watchAddrs[i] == base) {
            if (watchLogBudget > 0) {
                --watchLogBudget;
                Log("[WATCH] w" + std::to_string(width * 8) + " addr=" + HexStr(addr) +
                    " val=" + HexStr(val) + " pc=" + HexStr(g_GameContext.pc) +
                    " lr=" + HexStr(g_GameContext.lr) + " thr=" + HexStr(activeGuestThread) +
                    " r1=" + HexStr(g_GameContext.r[1]) + " r3=" + HexStr(g_GameContext.r[3]));
            }
            return;
        }
    }
}

// Trampolino per i thread libogc tuxedo (3.x). Ogni thread guest ha un fiber Win32 con il
// proprio stack host; le riprese dopo uno switch volontario passano da setjmp/longjmp e
// ricominciano dal PC salvato nel KThread.ctx (0x800A5CE4 per KThreadSwitchTo).
inline void CALLBACK GuestTuxedoFiberTrampoline(LPVOID) {
    std::jmp_buf localJmp;
    LPVOID selfFiber = GetCurrentFiber();
    g_Memory.fiberJmpBufs[selfFiber] = &localJmp;
    if (setjmp(localJmp) == 0) {
        static int s_tuxStartLog = 0;
        if (s_tuxStartLog < 64) {
            ++s_tuxStartLog;
            Log("[FIBER] tuxedo start thread=" + HexStr(g_Memory.activeGuestThread) +
                " pc=" + HexStr(g_GameContext.pc) + " lr=" + HexStr(g_GameContext.lr) +
                " r1=" + HexStr(g_GameContext.r[1]) + " r3=" + HexStr(g_GameContext.r[3]));
        }
    } else {
        static int s_tuxResumeLog = 0;
        if (s_tuxResumeLog < 64) {
            ++s_tuxResumeLog;
            Log("[FIBER] tuxedo longjmp-resume thread=" + HexStr(g_Memory.activeGuestThread) +
                " pc=" + HexStr(g_GameContext.pc) + " lr=" + HexStr(g_GameContext.lr) +
                " r1=" + HexStr(g_GameContext.r[1]) + " r3=" + HexStr(g_GameContext.r[3]));
        }
    }
    g_Memory.RunResumedFiberLoop(&g_GameContext);
    g_Memory.fiberJmpBufs.erase(selfFiber);
    static int s_tuxEndLog = 0;
    if (s_tuxEndLog < 16) {
        ++s_tuxEndLog;
        Log("[FIBER] tuxedo fiber terminato thread=" + HexStr(g_Memory.activeGuestThread) +
            " pc=" + HexStr(g_GameContext.pc));
    }
    // Non terminare il fiber: altri contesti potrebbero ancora puntarvi.
    for (;;) Sleep(1000);
}

inline void CALLBACK GuestContextTrampoline(LPVOID pc) {
    g_Memory.DispatchIndirectBranch(&g_GameContext, (uint32_t)(uintptr_t)pc);
    if (g_Memory.bootFiber && GetCurrentFiber() != g_Memory.bootFiber) SwitchToFiber(g_Memory.bootFiber);
}

inline void NativeWiiRuntime::SwitchGuestContext(PPCContext* ctx) {
    const uint32_t next = ctx->r[4];
    if ((next & 3u) || next < 0x80000000u || next >= 0x80000000u + MEM1_SIZE || !IsValidCodeTarget(ctx->lr)) return;
    EnsureBootFiber();
    if (!activeSwitchedContext) {
        activeSwitchedContext = ctx->r[3];
        switchedContexts[activeSwitchedContext] = GetCurrentFiber();
    }
    if (next == activeSwitchedContext) return;
    LPVOID& target = switchedContexts[next];
    if (!target) target = CreateFiber(2 * 1024 * 1024, GuestContextTrampoline, (LPVOID)(uintptr_t)ctx->lr);
    if (!target) return;
    activeSwitchedContext = next;
    SwitchToFiber(target);
}

inline void CALLBACK GuestFiberTrampoline(LPVOID) {
    uint32_t startPc = g_Memory.pendingFiberStartPc;
    g_Memory.DispatchIndirectBranch(&g_GameContext, startPc);
    if (g_Memory.bootFiber && GetCurrentFiber() != g_Memory.bootFiber) {
        SwitchToFiber(g_Memory.bootFiber);
    }
}

inline void CALLBACK GuestIdleFiberTrampoline(LPVOID) {
    while (true) {
        g_GameContext.msr |= 0x8000u;
        if (g_Memory.idleResumePc != 0) {
            uint32_t entry = g_Memory.idleResumePc;
            g_Memory.idleResumePc = 0;
            g_Memory.rfiUnwind = false;
            g_Memory.DispatchIndirectBranch(&g_GameContext, entry);
            g_Memory.rfiUnwind = false;
            g_Memory.deliveringIrq = false;
        } else {
            g_Memory.CheckPendingInterrupts(&g_GameContext);
            g_Memory.rfiUnwind = false;
            g_Memory.deliveringIrq = false;
            if (g_Memory.activeGuestThread == 0) {
                uint64_t ti0 = ProfUs();
                Sleep(1);
                g_Prof.usSleepIdle += ProfUs() - ti0;
            }
        }
    }
}

inline void NativeWiiRuntime::EnsureIdleFiber() {
    if (!idleFiber) {
        idleFiber = CreateFiber(2 * 1024 * 1024, GuestIdleFiberTrampoline, nullptr);
    }
}

inline void NativeWiiRuntime::ResumeCurrentFiberFromGuestContext() {
    LPVOID curFiber = GetCurrentFiber();
    auto it = fiberJmpBufs.find(curFiber);
    {
        static int s_swdbgLj = 0;
        if (s_swdbgLj < 256) {
            ++s_swdbgLj;
            Log("[SWDBG] LJ fiber=" + HexStr((uint32_t)(uintptr_t)curFiber) +
                " thr=" + HexStr(activeGuestThread) + " hasJmp=" + (it != fiberJmpBufs.end() && it->second ? "1" : "0") +
                " pc=" + HexStr(g_GameContext.pc) + " lr=" + HexStr(g_GameContext.lr) +
                " msr=" + HexStr(g_GameContext.msr) + " srr0=" + HexStr(g_GameContext.srr0) +
                " srr1=" + HexStr(g_GameContext.srr1) + " r1=" + HexStr(g_GameContext.r[1]) +
                " r2=" + HexStr(g_GameContext.r[2]) + " r3=" + HexStr(g_GameContext.r[3]) +
                " r9=" + HexStr(g_GameContext.r[9]) + " r12=" + HexStr(g_GameContext.r[12]) +
                " r13=" + HexStr(g_GameContext.r[13]) + " r14=" + HexStr(g_GameContext.r[14]) +
                " r30=" + HexStr(g_GameContext.r[30]) + " r31=" + HexStr(g_GameContext.r[31]) +
                " cr=" + HexStr(g_GameContext.cr) + " sprg2=" + HexStr(g_GameContext.sprg[2]));
        }
    }
    if (it != fiberJmpBufs.end() && it->second) {
        static int s_tuxLjLog = 0;
        if (s_tuxLjLog < 64) {
            ++s_tuxLjLog;
            Log("[FIBER] longjmp thread=" + HexStr(activeGuestThread) +
                " pc=" + HexStr(g_GameContext.pc) + " lr=" + HexStr(g_GameContext.lr) +
                " r1=" + HexStr(g_GameContext.r[1]) + " r3=" + HexStr(g_GameContext.r[3]));
        }
        std::longjmp(*it->second, 1);
    }
    static int s_tuxLjMiss = 0;
    if (s_tuxLjMiss < 16) {
        ++s_tuxLjMiss;
        Log("[FIBER] longjmp impossibile: fiber=" + HexStr((uint32_t)(uintptr_t)curFiber) +
            " thread=" + HexStr(activeGuestThread) + " pc=" + HexStr(g_GameContext.pc));
    }
    rfiUnwind = true;
}

inline void NativeWiiRuntime::RunResumedFiberLoop(PPCContext* ctx) {
    static int s_resumeLoopLog = 0;
    while (!guestExitRequested.load(std::memory_order_relaxed)) {
        uint32_t pc = ctx->pc;
        if (pc == 0 || pc == MAGIC_IRQ_RETURN) return;
        deliveringIrq = false;
        deliveringIrqPc = 0;
        inSystemCall = false;
        syscallReturnPc = 0;
        rfiUnwind = false;
        if (ctx->sprg[2] != 0) activeGuestThread = ctx->sprg[2];
        if (s_resumeLoopLog < 4096) {
            ++s_resumeLoopLog;
            Log("[FIBER] resume-loop thread=" + HexStr(activeGuestThread) +
                " pc=" + HexStr(pc) + " lr=" + HexStr(ctx->lr) +
                " r1=" + HexStr(ctx->r[1]) + " r3=" + HexStr(ctx->r[3]));
        }
        {
            static int s_swdbgEnter = 0;
            if (s_swdbgEnter < 6000) {
                ++s_swdbgEnter;
                Log("[SWDBG] ENTER fiber=" + HexStr((uint32_t)(uintptr_t)GetCurrentFiber()) +
                    " thr=" + HexStr(activeGuestThread) + " sprg2=" + HexStr(ctx->sprg[2]) +
                    " osThr=" + HexStr(Read32(0x800000E4u)) +
                    " pc=" + HexStr(pc) + " lr=" + HexStr(ctx->lr) +
                    " msr=" + HexStr(ctx->msr) + " srr0=" + HexStr(ctx->srr0) + " srr1=" + HexStr(ctx->srr1) +
                    " r0=" + HexStr(ctx->r[0]) + " r1=" + HexStr(ctx->r[1]) +
                    " r2=" + HexStr(ctx->r[2]) + " r3=" + HexStr(ctx->r[3]) +
                    " r9=" + HexStr(ctx->r[9]) + " r12=" + HexStr(ctx->r[12]) +
                    " r13=" + HexStr(ctx->r[13]) + " r14=" + HexStr(ctx->r[14]) +
                    " r30=" + HexStr(ctx->r[30]) + " r31=" + HexStr(ctx->r[31]) +
                    " cr=" + HexStr(ctx->cr) + " ctr=" + HexStr(ctx->ctr));
            }
            if (ctx->r[1] < 0x80000000u || ctx->msr == 0u || ctx->r[13] != 0x801BD4A0u) {
                static int s_swdbgBad = 0;
                if (s_swdbgBad < 300) {
                    ++s_swdbgBad;
                    Log("[SWDBG] BADSTATE fiber=" + HexStr((uint32_t)(uintptr_t)GetCurrentFiber()) +
                        " thr=" + HexStr(activeGuestThread) + " sprg2=" + HexStr(ctx->sprg[2]) +
                        " pc=" + HexStr(pc) + " lr=" + HexStr(ctx->lr) +
                        " msr=" + HexStr(ctx->msr) + " srr0=" + HexStr(ctx->srr0) + " srr1=" + HexStr(ctx->srr1) +
                        " r0=" + HexStr(ctx->r[0]) + " r1=" + HexStr(ctx->r[1]) +
                        " r2=" + HexStr(ctx->r[2]) + " r3=" + HexStr(ctx->r[3]) +
                        " r9=" + HexStr(ctx->r[9]) + " r12=" + HexStr(ctx->r[12]) +
                        " r13=" + HexStr(ctx->r[13]) + " r14=" + HexStr(ctx->r[14]) +
                        " r30=" + HexStr(ctx->r[30]) + " r31=" + HexStr(ctx->r[31]) +
                        " cr=" + HexStr(ctx->cr) + " ctr=" + HexStr(ctx->ctr));
                }
            }
        }
        bool dispatchedNative = false;
        if (IsValidCodeTarget(pc)) {
            uint8_t top = (pc >> 24) & 0xF8;
            if (top == 0x80 || top == 0x00 || top == 0xC0 || top == 0xE0) {
                uint32_t idx = (pc & (MEM1_SIZE - 1)) >> 2;
                if (idx < (MEM1_SIZE / 4) && dispatchTable[idx]) {
                    uint64_t ds0 = ProfCyc(), dg0 = g_Prof.cycGxProc, dw0 = g_Prof.cycWgPipe;
                    dispatchTable[idx](ctx);
                    uint64_t dt = ProfCyc() - ds0;
                    uint64_t sub = (g_Prof.cycGxProc - dg0) + (g_Prof.cycWgPipe - dw0);
                    g_Prof.cycDispStat += (dt > sub) ? (dt - sub) : 0ULL;
                    dispatchedNative = true;
                }
            }
        }
        if (!dispatchedNative) {
            DispatchIndirectBranch(ctx, pc);
            if (rfiUnwind) { rfiUnwind = false; continue; }
            if (ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) return;
            if (ctx->pc == pc) {
                static int s_noProg = 0;
                if (s_noProg < 16) {
                    ++s_noProg;
                    Log("[FIBER] resume-loop senza progresso thread=" + HexStr(activeGuestThread) +
                        " pc=" + HexStr(pc) + " msr=" + HexStr(ctx->msr));
                }
                return;
            }
            continue;
        }
        // Funzione registrata eseguita nativamente: se ritorna, l'istruzione blr riporta a LR.
        if (rfiUnwind) { rfiUnwind = false; continue; }
        if (ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) return;
        ctx->pc = ctx->lr;
    }
}

inline bool NativeWiiRuntime::ConsumeWokeFromIdle(PPCContext* ctx) {
    if (!wokeFromIdle) return false;
    wokeFromIdle = false;
    if (ctx->pc == MAGIC_IRQ_RETURN) return true;
    if (wokeResumePc != 0) {
        ctx->pc = wokeResumePc;
        wokeResumePc = 0;
    }
    // OSSaveContext returns 1 when thread context is resumed by OSLoadContext
    ctx->r[3] = 1;
    for (int s = 0; s < 64; ++s) {
        bool ret = false;
        if (!Step(ctx, &ret) || ret) break;
    }
    return true;
}

inline bool NativeWiiRuntime::ShouldUnwindRfi(PPCContext* ctx) {
    if (rfiUnwind) return true;
    return ConsumeWokeFromIdle(ctx);
}

inline void NativeWiiRuntime::CheckPendingInterrupts(PPCContext* ctx) {
    {
        auto& d = tempThrDiag[activeGuestThread];
        d.pumps++;
        d.lastPc = ctx ? ctx->pc : 0;
        uint64_t nowDiagTb = GetTimeBaseTicks();
        if (nowDiagTb - tempThrLastLogTb >= 121500000ULL) {
            tempThrLastLogTb = nowDiagTb;
            std::string line = "[THRDIAG] active=" + HexStr(activeGuestThread) + " pc=" + HexStr(ctx ? ctx->pc : 0) +
                               " msr=" + HexStr(ctx ? ctx->msr : 0);
            for (auto& kv : tempThrDiag) {
                line += " | th=" + HexStr(kv.first) + " pumps=" + std::to_string(kv.second.pumps) +
                        " sw=" + std::to_string(kv.second.switches) + " pc=" + HexStr(kv.second.lastPc);
                const uint32_t t = kv.first;
                if (t >= 0x80000000u && t + 0x300u < 0x81800000u && (t & 3u) == 0) {
                    line += " nx=" + HexStr(Read32(t + 0x2c0)) +
                            " st=" + std::to_string(Read16(t + 0x2c8)) +
                            " su=" + std::to_string(Read16(t + 0x2ca)) +
                            " pr=" + std::to_string(Read16(t + 0x2cc)) +
                            " bp=" + std::to_string(Read16(t + 0x2ce)) +
                            " wq=" + HexStr(Read32(t + 0x2e0)) +
                            " wt=" + HexStr(Read32(t + 0x2e4));
                }
            }
            Log(line);
        }
    }
    if (!HwIrqEnabled() || deliveringIrq || !(ctx->msr & 0x8000u)) return;

    uint64_t nowTb = GetTimeBaseTicks();
    {
        const uint64_t framePeriod = 60750000ULL / (viRefreshHz ? viRefreshHz : 60u);
        const bool fields = ViInterlaced() && FieldSeparated();
        const uint64_t period = fields ? framePeriod / 2 : framePeriod;
        if (nowTb - lastViTbTicks >= period) {
            lastViTbTicks = nowTb;
            if (fields) {
                viCurrentFieldTop = viNextFieldTop;
                viNextFieldTop = !viNextFieldTop;
                viFieldSeq.fetch_add(1, std::memory_order_release);
                if (viCurrentFieldTop) {
                    piIntSr |= 0x00000100u; // VI Retrace Interrupt solo a inizio frame (campo top)
                    mmioStore[0x2030 >> 1] |= 0x8000u;
                    beamPos = 1u;
                    PumpSiPoll();
                }
            } else {
                piIntSr |= 0x00000100u; // VI Retrace Interrupt
                mmioStore[0x2030 >> 1] |= 0x8000u; // VI_DI0.INT asserted
                beamPos = 1u;
                PumpSiPoll();
            }
        }
    }

    // Pump /dev/usb/oh1/57e/305 (Wii BT HCI/ACL + periodic Wiimote HID reports) + deferred /dev/di replies
    {
        while (!delayedIpcReplies.empty() && nowTb >= delayedIpcReplies.front().readyTb) {
            pendingIpcReplies.push_back(delayedIpcReplies.front().msgAddr);
            delayedIpcReplies.pop_front();
        }
        std::vector<uint32_t> btReady;
        ios.PollUsbBt(mem1, MEM1_SIZE, mem2, MEM2_SIZE, nowTb, btReady);
        for (uint32_t r : btReady) {
            if (r != 0) pendingIpcReplies.push_back(r);
        }
        if ((ipcCtrl & 0x04u) == 0 && !pendingIpcReplies.empty()) {
            uint32_t replyAddr = pendingIpcReplies.front();
            pendingIpcReplies.pop_front();
            ipcArmMsg = replyAddr;
            ipcCtrl |= 0x04u;
            if (ipcCtrl & 0x30u) {
                hwIrqFlag |= 0x40000000u;
                if (hwIrqMask & 0x40000000u) piIntSr |= 0x00004000u;
            }
        }
        if (auto bt = ios.GetUsbBt()) {
            while (!bt->debugLogs.empty()) {
                Log(bt->debugLogs.front());
                bt->debugLogs.erase(bt->debugLogs.begin());
            }
        }
        if (((ipcCtrl & 0x14u) == 0x14u) || ((ipcCtrl & 0x22u) == 0x22u)) {
            hwIrqFlag |= 0x40000000u;
            if (hwIrqMask & 0x40000000u) piIntSr |= 0x00004000u;
        }
        if (cpBpArmed && nowTb >= cpBpReadyTb) {
            cpBpArmed = false;
            if (cpCr & 0x0002u) cpSr |= 0x0010u;
        }
        TryPushDspBootSync();
        if (dspInitMailArmed && nowTb >= dspInitReadyTb && dspOutMails.empty() &&
            !(dspCsr & 0x0080u) && !dspAsndMode) {
            dspInitMailArmed = false;
            dspOutMails.push_back(0xDCD10000u);
            dspCsr |= 0x0080u;
            ++dspInitTokenCount;
            if (dspInitTokenCount <= 4u) {
                Log("[DSP] init token 0xDCD10000 #" + std::to_string(dspInitTokenCount));
            }
        }
        if (!dspAsndReplies.empty() && nowTb >= dspAsndReplies.front().readyTb &&
            dspOutMails.empty() && !(dspCsr & 0x0080u) && !dspInitMailArmed &&
            !dspResumeArmed && !dspAsndExpectVect) {
            const uint32_t rv = dspAsndReplies.front().value;
            dspAsndReplies.pop_front();
            dspOutMails.push_back(rv);
            dspCsr |= 0x0080u;
            ++dspReplyDeliveredCount;
            if (dspReplyLogCount < 40u || (dspReplyDeliveredCount & 255u) == 0u) {
                if (dspReplyLogCount < 40u) ++dspReplyLogCount;
                Log("[DSP] reply delivered " + HexStr(rv) + " n=" + std::to_string(dspReplyDeliveredCount) +
                    " pending=" + std::to_string(dspAsndReplies.size()));
            }
        }
        if (dspResumeArmed && nowTb >= dspResumeReadyTb && !dspAsndMode) {
            dspResumeArmed = false;
            dspOutMails.push_back(0xDCD10001u);
            dspCsr |= 0x0080u;
            ++dspResumeCount;
            if (dspResumeCount <= 8u) {
                Log("[DSP] AX resume token 0xDCD10001 #" + std::to_string(dspResumeCount));
            }
        }
        if (aiDmaArmed && nowTb >= aiDmaReadyTb) {
            if (dspResumeArmed || dspInitMailArmed || (dspCsr & 0x0080u) || !dspAsndReplies.empty() ||
                dspAsndExpectVect || !dspOutMails.empty()) {
                aiDmaReadyTb = nowTb + 2000ULL; // Consegna prima token DSP di AIDINT
            } else {
                uint16_t lenCtrl = (uint16_t)(mmioStore[0x5036u >> 1] & 0xFFFFu);
                if (lenCtrl & 0x8000u) {
                    uint32_t dmaLen = (lenCtrl & 0x7FFFu) << 5;
                    const uint32_t aiRate = AiSampleRate();
                    const uint64_t byteTicks = (aiRate >= 48000u) ? 316ULL : 474ULL;
                    uint64_t ticks = std::max<uint64_t>(45000ULL, (uint64_t)dmaLen * byteTicks);
                    aiDmaPeriodTb = ticks;
                    aiDmaStartTb = nowTb;
                    aiDmaReadyTb = nowTb + ticks;
                    if (onAiDma && dmaLen >= 4u) {
                        uint32_t hi = mmioStore[0x5030u >> 1] & 0x1FFFu;
                        uint32_t lo = mmioStore[0x5032u >> 1] & 0xFFE0u;
                        uint32_t phys = ((hi << 16) | lo) & 0x1FFFFFFFu;
                        const uint8_t* ptr = GuestToHost(phys, dmaLen);
                        if (ptr) {
                            onAiDma(reinterpret_cast<const int16_t*>(ptr), dmaLen / 2u, aiRate);
                        }
                    }
                    dspCsr |= 0x0008u; // AIDINT
                } else {
                    aiDmaArmed = false;
                }
            }
        }
    }

    // Check Decrementer (0x80000900)
    if (decArmed && Read32(0x80000900u) != 0u) {
        uint64_t elapsed = nowTb - decStartTb;
        if (elapsed >= (uint64_t)decStartVal) {
            decArmed = false;
            ctx->dec = 0xFFFFFFFFu;
            const bool tuxedo = IsTuxedoKernel();
            uint32_t preDecThread = activeGuestThread;
            if (preDecThread != 0) SaveFiberFpu(preDecThread, ctx);
            deliveringIrq = true;
            rfiUnwind = false;
            if (diagLogCount < 48) {
                ++diagLogCount;
                Log("[IRQ] DEC 0x80000900 fire, curThread=" + HexStr(Read32(0x800000E4u)) +
                    " tux=" + (tuxedo ? "1" : "0") + " activeTh=" + HexStr(preDecThread) +
                    " pc=" + HexStr(ctx->pc) + " msr=" + HexStr(ctx->msr));
            }
            uint32_t savedPc = ctx->pc;
            if (tuxedo) {
                // libogc tuxedo: SRR0 = PC interrotto reale, SRR1 = MSR originale (RI=1 per il
                // test nested in PPCExcptEntryGeneral), live MSR senza EE e senza RI (handler in eccezione).
                ctx->srr0 = savedPc;
                ctx->srr1 = ctx->msr;
                ctx->msr &= ~(0x8000u | 0x0002u);
                deliveringIrqPc = savedPc;
            } else {
                ctx->srr0 = MAGIC_IRQ_RETURN;
                ctx->srr1 = ctx->msr;
                ctx->msr &= ~0x8000u;
            }
            DispatchIndirectBranch(ctx, 0x80000900u);
            rfiUnwind = false;
            ctx->pc = savedPc;
            if (tuxedo) deliveringIrqPc = 0;
            deliveringIrq = false;
            if (preDecThread != 0 && activeGuestThread == preDecThread) {
                RestoreFiberFpu(preDecThread, ctx);
            }
        }
    }

    if (Read32(0x80000500u) == 0u) {
        static int s_vecNullLog = 0;
        uint32_t pendVec = ComputePiIntSr() & piIntMr;
        if (pendVec != 0 && s_vecNullLog++ < 8) {
            Log("[IRQ] vettore 0x80000500 nullo, pending=" + HexStr(pendVec) + " msr=" + HexStr(ctx->msr) +
                " ipcCtrl=" + HexStr(ipcCtrl) + " hwFlag=" + HexStr(hwIrqFlag) + " hwMask=" + HexStr(hwIrqMask));
        }
        return; // OSExceptionInit non ancora eseguito
    }

    uint32_t activeSr = ComputePiIntSr();
    if ((activeSr & piIntMr) == 0) return;

    const bool tuxedo = IsTuxedoKernel();
    deliveringIrq = true;
    for (int iter = 0; iter < 32; ++iter) {
        deliveringIrq = true;
        uint32_t srNow = ComputePiIntSr();
        uint32_t pending = srNow & piIntMr;
        if (pending == 0 || !(ctx->msr & 0x8000u)) break;

        if (diagLogCount < 32) {
            ++diagLogCount;
            Log("[IRQ] ExtInt pending=" + HexStr(pending) + " piSr=" + HexStr(srNow) + " piMr=" + HexStr(piIntMr) +
                " peSr=" + HexStr(gx.peStatus) + " hwFlag=" + HexStr(hwIrqFlag) + " hwMask=" + HexStr(hwIrqMask) +
                " osMaskC4=" + HexStr(Read32(0x800000C4u)) + " C8=" + HexStr(Read32(0x800000C8u)) +
                " ipcCtrl=" + HexStr(ipcCtrl) + " curCtx=" + HexStr(Read32(0x800000D4u)) +
                " tux=" + (tuxedo ? "1" : "0") + " activeTh=" + HexStr(activeGuestThread) +
                " pc=" + HexStr(ctx->pc) + " msr=" + HexStr(ctx->msr));
        }

        uint32_t beforeArm  = ipcArmMsg;
        uint32_t beforeCtrl = ipcCtrl;
        uint16_t beforePe   = gx.peStatus;
        uint16_t beforeCpSr = cpSr;
        uint16_t beforeCpCr = cpCr;
        uint16_t beforeDsp  = dspCsr;
        uint32_t beforeSiComCsr = siComCsr;
        uint32_t beforeSiSr     = siSr;
        uint32_t preIrqThread = activeGuestThread;
        if (preIrqThread != 0) SaveFiberFpu(preIrqThread, ctx);
        rfiUnwind = false;
        uint32_t savedPc = ctx->pc;
        if (tuxedo) {
            ctx->srr0 = savedPc;
            ctx->srr1 = ctx->msr;
            ctx->msr &= ~(0x8000u | 0x0002u);
            deliveringIrqPc = savedPc;
        } else {
            ctx->srr0 = MAGIC_IRQ_RETURN;
            ctx->srr1 = ctx->msr;
            ctx->msr &= ~0x8000u;
        }
        DispatchIndirectBranch(ctx, 0x80000500u);
        rfiUnwind = false;
        ctx->pc = savedPc;
        if (tuxedo) deliveringIrqPc = 0;
        if (preIrqThread != 0 && activeGuestThread == preIrqThread) {
            RestoreFiberFpu(preIrqThread, ctx);
        }

        uint32_t srAfter = ComputePiIntSr();
        if ((srAfter & piIntMr) == pending && ipcArmMsg == beforeArm && ipcCtrl == beforeCtrl &&
            gx.peStatus == beforePe && cpSr == beforeCpSr && cpCr == beforeCpCr && dspCsr == beforeDsp &&
            siComCsr == beforeSiComCsr && siSr == beforeSiSr) {
            // Handler non ha azzerato i bit pendenti (es. IRQ mascherata in 0x800000C4): non scartare dspCsr!
            piIntSr &= ~pending;
            break;
        }
    }
    deliveringIrq = false;
}

inline bool NativeWiiRuntime::GuestSelfLoopYield(PPCContext* ctx, uint32_t pc) {
    if (ctx->pc != pc) return true;
    // Controllo temporizzato: nelle prime 1023 iterazioni non si tocca l'orologio.
    if ((++spinLoopCounter & 0x3FFu) != 0u) return false;
    uint64_t nowTb = GetTimeBaseTicks();
    if (nowTb - lastSpinPumpTb < 20250ULL) return false; // ~1/3 di millisecondo
    lastSpinPumpTb = nowTb;
    CheckPendingInterrupts(ctx);
    if (rfiUnwind || ctx->pc != pc || ctx->pc == MAGIC_IRQ_RETURN) return true;
    Sleep(0);
    return false;
}

WII_FORCEINLINE void PumpInterruptsIfNeeded(PPCContext* ctx) {
    if ((ctx->msr & 0x8000u) == 0) return;
    if (!g_Memory.HwIrqEnabled() || g_Memory.deliveringIrq) return;
    if ((++g_Memory.pollCounter & 0x3FFu) == 0u) {
        g_Memory.CheckPendingInterrupts(ctx);
    }
}

inline void PPC_SetMSR(PPCContext* ctx, uint32_t newMsr) {
    uint32_t oldMsr = ctx->msr;
    ctx->msr = newMsr;
    if (newMsr & 0x00040000u) {
        // The guest idle loop requests power saving until an interrupt arrives.
        ctx->msr &= ~0x00040000u;
        if ((++g_Memory.spinLoopCounter & 0x3FFu) == 0) {
            g_Memory.CheckPendingInterrupts(ctx);
            Sleep(0);
        }
    }
    if ((newMsr & 0x8000u) && g_Memory.disc.isOpen && !g_Memory.IsTuxedoKernel() &&
        g_Memory.Read32(0x800000E4u) == 0u &&
        g_Memory.activeGuestThread != 0 && GetCurrentFiber() != g_Memory.idleFiber) {
        uint32_t sleepingThread = g_Memory.activeGuestThread;
        g_Memory.EnsureBootFiber();
        g_Memory.EnsureIdleFiber();
        if (g_Memory.idleFiber) {
            g_Memory.SaveFiberFpu(sleepingThread, ctx);
            g_Memory.fibers[sleepingThread].handle = GetCurrentFiber();
            g_Memory.fibers[sleepingThread].parkedInIdle = true;
            g_Memory.idleResumePc = ctx->lr;
            g_Memory.activeGuestThread = 0;
            g_Memory.deliveringIrq = false;
            SwitchToFiber(g_Memory.idleFiber);
            g_Memory.fibers[sleepingThread].parkedInIdle = false;
            g_Memory.wokeResumePc = g_Memory.fibers[sleepingThread].resumePc;
            g_Memory.wokeFromIdle = true;
            return;
        }
    }
    if (!(oldMsr & 0x8000u) && (newMsr & 0x8000u)) {
        g_Memory.CheckPendingInterrupts(ctx);
    }
}

inline void PPC_SystemCall(PPCContext* ctx, uint32_t nextPc) {
    if (g_Memory.Read32(0x80000C00u) == 0u) return;
    ctx->srr0 = nextPc;
    ctx->srr1 = ctx->msr;
    ctx->msr &= ~0x8000u;
    if (g_Memory.IsTuxedoKernel()) ctx->msr &= ~0x0002u; // tuxedo: handler in eccezione (RI=0)
    // Il vettore syscall (tuxedo 0x80000C00 -> PPCExcptDefaultScHandler) termina con rfi
    // verso nextPc: senza marcatore il DispatchIndirectBranch continuerebbe a interpretare
    // il codice interrotto dopo l'rfi (eseguendo l'epilogo del chiamante con r1 sbagliato).
    const bool prevInSyscall = g_Memory.inSystemCall;
    const uint32_t prevSyscallPc = g_Memory.syscallReturnPc;
    g_Memory.inSystemCall = true;
    g_Memory.syscallReturnPc = nextPc;
    g_Memory.rfiUnwind = false;
    g_Memory.DispatchIndirectBranch(ctx, 0x80000C00u);
    g_Memory.inSystemCall = prevInSyscall;
    g_Memory.syscallReturnPc = prevSyscallPc;
    g_Memory.rfiUnwind = false;
    ctx->pc = nextPc;
}

inline void PPC_HandleRfi(PPCContext* ctx) {
    uint32_t targetPc = ctx->srr0;
    ctx->msr = ctx->srr1;
    ctx->pc = targetPc;

    // libogc tuxedo (3.x) con threading: vera commutazione di fiber Win32.
    // Riconoscimento switch: SPRG2 = KThread* del nuovo thread, allineato in MEM1, e
    // Read32(SPRG2) == SRR0 (il campo +0 di KThread e' ctx.pc, caricato da .Lirq_return).
    if (g_Memory.IsTuxedoKernel()) {
        uint32_t newThread = ctx->sprg[2];
        if (newThread != 0 && newThread != g_Memory.activeGuestThread &&
            (newThread & 3u) == 0 && (newThread - 0x80000000u) < MEM1_SIZE &&
            targetPc != MAGIC_IRQ_RETURN && g_Memory.Read32(newThread) == targetPc) {
            g_Memory.EnsureBootFiber();
            const bool wasDelivering = g_Memory.deliveringIrq;
            const uint32_t prevThread = g_Memory.activeGuestThread;
            LPVOID currentFiber = GetCurrentFiber();
            if (prevThread != 0 && prevThread != newThread) {
                auto pit = g_Memory.fibers.find(prevThread);
                if (pit == g_Memory.fibers.end()) {
                    NativeWiiRuntime::GuestFiber gf;
                    gf.handle = currentFiber;
                    pit = g_Memory.fibers.emplace(prevThread, gf).first;
                } else if (!pit->second.handle) {
                    pit->second.handle = currentFiber;
                }
                if (!pit->second.parkedInIdle && !wasDelivering) {
                    g_Memory.SaveFiberFpu(prevThread, ctx);
                }
                pit->second.suspendedInIrq = wasDelivering;
            }
            g_Memory.activeGuestThread = newThread;
            g_Memory.tempThrDiag[newThread].switches++;
            g_Memory.deliveringIrq = false;
            g_Memory.deliveringIrqPc = 0;
            g_Memory.inSystemCall = false;
            g_Memory.syscallReturnPc = 0;
            g_Memory.rfiUnwind = false;
            {
                auto fit = g_Memory.fibers.find(newThread);
                if (fit != g_Memory.fibers.end() && fit->second.hasSavedFpu) {
                    std::memcpy(ctx->f, fit->second.fpr, sizeof(ctx->f));
                    ctx->fpscr = fit->second.fpscr;
                } else {
                    std::memset(ctx->f, 0, sizeof(ctx->f));
                    ctx->fpscr = 0;
                }
            }
            NativeWiiRuntime::GuestFiber& nf = g_Memory.fibers[newThread];
            if (!nf.handle) {
                nf.startPc = targetPc;
                nf.handle = CreateFiber(2 * 1024 * 1024, GuestTuxedoFiberTrampoline, nullptr);
                static int s_tuxCreateLog = 0;
                if (s_tuxCreateLog < 64) {
                    ++s_tuxCreateLog;
                    Log("[FIBER] create tuxedo thread=" + HexStr(newThread) +
                        " pc=" + HexStr(targetPc) + " fiber=" + HexStr((uint32_t)(uintptr_t)nf.handle));
                }
            }
            if (nf.handle && nf.handle != currentFiber) {
                static int s_tuxSwitchLog = 0;
                if (s_tuxSwitchLog < 20000) {
                    ++s_tuxSwitchLog;
                    Log("[FIBER] switch " + HexStr(prevThread) + " -> " + HexStr(newThread) +
                        " pc=" + HexStr(targetPc) + " inIrq=" + (wasDelivering ? "1" : "0") +
                        " srr1=" + HexStr(ctx->srr1));
                }
                LPVOID targetFiber = nf.handle;
                {
                    static int s_swdbgSw = 0;
                    if (s_swdbgSw < 3000) {
                        ++s_swdbgSw;
                        std::string s = "[SWDBG] SW prev=" + HexStr(prevThread) + " new=" + HexStr(newThread) +
                            " tgtPc=" + HexStr(targetPc) + " wasDeliv=" + (wasDelivering ? "1" : "0") +
                            " curFiber=" + HexStr((uint32_t)(uintptr_t)currentFiber) +
                            " tgtFiber=" + HexStr((uint32_t)(uintptr_t)targetFiber) +
                            " ctxPc=" + HexStr(ctx->pc) + " msr=" + HexStr(ctx->msr) +
                            " lr=" + HexStr(ctx->lr) + " r1=" + HexStr(ctx->r[1]) +
                            " r2=" + HexStr(ctx->r[2]) + " r3=" + HexStr(ctx->r[3]) +
                            " r12=" + HexStr(ctx->r[12]) + " r13=" + HexStr(ctx->r[13]) +
                            " sprg2=" + HexStr(ctx->sprg[2]) + " srr0=" + HexStr(ctx->srr0) +
                            " srr1=" + HexStr(ctx->srr1) + " suspNew=" + (nf.suspendedInIrq ? "1" : "0");
                        if ((newThread - 0x80000000u) + 0x300u < MEM1_SIZE) {
                            s += " | NEWK pc=" + HexStr(g_Memory.Read32(newThread)) + " msr=" + HexStr(g_Memory.Read32(newThread + 4)) +
                                 " lr=" + HexStr(g_Memory.Read32(newThread + 12)) + " r1=" + HexStr(g_Memory.Read32(newThread + 0x1c)) +
                                 " r2=" + HexStr(g_Memory.Read32(newThread + 0x20)) + " r3=" + HexStr(g_Memory.Read32(newThread + 0x24)) +
                                 " r12=" + HexStr(g_Memory.Read32(newThread + 0x48)) + " r13=" + HexStr(g_Memory.Read32(newThread + 0x4c)) +
                                 " r14=" + HexStr(g_Memory.Read32(newThread + 0x50)) + " r31=" + HexStr(g_Memory.Read32(newThread + 0x94));
                        }
                        if (prevThread != 0 && (prevThread - 0x80000000u) + 0x300u < MEM1_SIZE) {
                            s += " | PREVK pc=" + HexStr(g_Memory.Read32(prevThread)) + " msr=" + HexStr(g_Memory.Read32(prevThread + 4)) +
                                 " r1=" + HexStr(g_Memory.Read32(prevThread + 0x1c)) + " r13=" + HexStr(g_Memory.Read32(prevThread + 0x4c));
                        }
                        Log(s);
                    }
                }
                SwitchToFiber(targetFiber);
                {
                    static int s_swdbgRet = 0;
                    if (s_swdbgRet < 3000) {
                        ++s_swdbgRet;
                        uint32_t curThread = g_Memory.activeGuestThread;
                        auto rit = g_Memory.fibers.find(curThread);
                        bool resumedInIrq = (rit != g_Memory.fibers.end()) && rit->second.suspendedInIrq;
                        Log("[SWDBG] SWRET me=" + HexStr(prevThread) + " active=" + HexStr(curThread) +
                            " resumedInIrq=" + (resumedInIrq ? "1" : "0") +
                            " ctxPc=" + HexStr(ctx->pc) + " msr=" + HexStr(ctx->msr) +
                            " srr0=" + HexStr(ctx->srr0) + " srr1=" + HexStr(ctx->srr1) +
                            " lr=" + HexStr(ctx->lr) + " r1=" + HexStr(ctx->r[1]) +
                            " r2=" + HexStr(ctx->r[2]) + " r3=" + HexStr(ctx->r[3]) +
                            " r12=" + HexStr(ctx->r[12]) + " r13=" + HexStr(ctx->r[13]) +
                            " sprg2=" + HexStr(ctx->sprg[2]));
                    }
                }
                // Al ritorno su questo fiber: il contesto del nostro thread e' stato ricaricato
                // in g_GameContext dal path di switch (rfi). Se questo fiber era sospeso dentro
                // la gestione di un IRQ (prelazione), lo stack host contiene i frame nativi
                // interrotti (es. funzione ricompilata -> EvaluateCondition -> CheckPendingInterrupts
                // -> DispatchIndirectBranch -> rfi): NON va abbandonato con longjmp. Si segnala
                // solo rfiUnwind, cosi' l'IRQ si srotola fino al punto di interruzione e il codice
                // nativo riprende con lo stato guest ripristinato dal context switch.
                // Per gli switch volontari (fuori IRQ) invece il contesto KThread punta a un
                // punto di ripresa interpretabile (es. 0x800A5CE4) e si usa longjmp.
                uint32_t curThread = g_Memory.activeGuestThread;
                auto rit = g_Memory.fibers.find(curThread);
                bool resumedInIrq = (rit != g_Memory.fibers.end()) && rit->second.suspendedInIrq;
                if (resumedInIrq) {
                    static int s_tuxPreemptLog = 0;
                    if (s_tuxPreemptLog < 512) {
                        ++s_tuxPreemptLog;
                        Log("[FIBER] preempt-resume thread=" + HexStr(curThread) +
                            " pc=" + HexStr(ctx->pc) + " (unwind stack IRQ)");
                    }
                    g_Memory.rfiUnwind = true;
                    return;
                }
                g_Memory.ResumeCurrentFiberFromGuestContext();
                g_Memory.rfiUnwind = true;
                return;
            }
            return;
        }
        // Nessuno switch: uscita da IRQ prelazione (stesso thread, PC salvato) o da syscall.
        if ((g_Memory.inSystemCall && targetPc == g_Memory.syscallReturnPc) ||
            (g_Memory.deliveringIrq && g_Memory.deliveringIrqPc != 0 &&
             targetPc == g_Memory.deliveringIrqPc && ctx->sprg[2] == g_Memory.activeGuestThread)) {
            g_Memory.rfiUnwind = true;
            return;
        }
        // RFI generico (vettore/entry exception): prosegue nell'interprete verso targetPc.
        return;
    }

    // libogc tuxedo (3.x): sia gli switch da codice normale (__PPCContextJump) sia quelli
    // in contesto IRQ (epilogo eccezione con __ppc_next_ctx) caricando il contesto del nuovo
    // thread impostano SPRG2 = KThread* e SRR0 = pc salvato (campo +0 della struttura),
    // terminando in rfi. Senza un vero switch di fiber Win32, il codice nativo ricompilato
    // dello switchatore continua sui frame del thread sbagliato (corruzione). Discriminante
    // anti-falsi-positivi (altre OS usano SPRG2 come scratch): SPRG2 in MEM1, allineato, e
    // Read32(SPRG2) == SRR0.
    {
        uint32_t newThread = ctx->sprg[2];
        if (newThread != 0 && newThread != g_Memory.activeGuestThread &&
            (newThread & 3u) == 0 && (newThread - 0x80000000u) < MEM1_SIZE &&
            targetPc != MAGIC_IRQ_RETURN && g_Memory.Read32(newThread) == targetPc) {
            g_Memory.EnsureBootFiber();
            uint32_t prevThread = g_Memory.activeGuestThread;
            if (prevThread != 0 && prevThread != newThread && !g_Memory.fibers.count(prevThread)) {
                g_Memory.fibers[prevThread] = { GetCurrentFiber(), 0, false, 0 };
            }
            g_Memory.activeGuestThread = newThread;
            g_Memory.tempThrDiag[newThread].switches++;
            g_Memory.deliveringIrq = false;
            auto it = g_Memory.fibers.find(newThread);
            if (it == g_Memory.fibers.end() || it->second.handle == nullptr) {
                g_Memory.pendingFiberStartPc = targetPc;
                LPVOID nf = CreateFiber(2 * 1024 * 1024, GuestFiberTrampoline, nullptr);
                if (nf) {
                    g_Memory.fibers[newThread] = { nf, targetPc, false, 0 };
                    it = g_Memory.fibers.find(newThread);
                }
            }
            if (it != g_Memory.fibers.end() && it->second.handle && it->second.handle != GetCurrentFiber()) {
                SwitchToFiber(it->second.handle);
                // Ripresi: l'epilogo dell'altro thread ha ricaricato i nostri registri.
                g_Memory.rfiUnwind = true;
                return;
            }
        }
    }

    uint32_t curOsThread = g_Memory.Read32(0x800000E4u);
    if (curOsThread != 0 && curOsThread != g_Memory.activeGuestThread) {
        g_Memory.EnsureBootFiber();
        uint32_t prevThread = g_Memory.activeGuestThread;
        bool wasIdle = (prevThread == 0);
        if (prevThread != 0) {
            if (!g_Memory.fibers.count(prevThread)) {
                g_Memory.fibers[prevThread] = { GetCurrentFiber(), 0, false, 0 };
            }
            // If deliveringIrq is active, preIrqThread's clean pre-IRQ FPU was already saved before 0x80000500/900
            if (!g_Memory.deliveringIrq) {
                g_Memory.SaveFiberFpu(prevThread, ctx);
            }
        }
        g_Memory.activeGuestThread = curOsThread;
        g_Memory.deliveringIrq = false;
        auto it = g_Memory.fibers.find(curOsThread);
        if (it != g_Memory.fibers.end() && it->second.handle != nullptr) {
            it->second.resumePc = targetPc;
            static int s_fiberLog = 0;
            if (s_fiberLog < 64) {
                ++s_fiberLog;
                Log("[FIBER] switch " + HexStr(prevThread) + " -> " + HexStr(curOsThread) + " srr0=" + HexStr(targetPc));
            }
            g_Memory.RestoreFiberFpu(curOsThread, ctx);
            SwitchToFiber(it->second.handle);
        } else {
            static int s_fiberCreateLog = 0;
            if (s_fiberCreateLog < 32) {
                ++s_fiberCreateLog;
                Log("[FIBER] create+switch " + HexStr(prevThread) + " -> " + HexStr(curOsThread) + " srr0=" + HexStr(targetPc));
            }
            std::memset(ctx->f, 0, sizeof(ctx->f));
            ctx->fpscr = 0;
            g_Memory.pendingFiberStartPc = targetPc;
            LPVOID nf = CreateFiber(2 * 1024 * 1024, GuestFiberTrampoline, nullptr);
            if (nf) {
                g_Memory.fibers[curOsThread] = { nf, targetPc, false, 0 };
                SwitchToFiber(nf);
            }
        }
        if (wasIdle || g_GameContext.pc == MAGIC_IRQ_RETURN) {
            g_Memory.rfiUnwind = true;
        }
        return;
    }

    if (targetPc == MAGIC_IRQ_RETURN ||
        (g_Memory.inSystemCall && targetPc == g_Memory.syscallReturnPc)) {
        g_Memory.rfiUnwind = true;
    }
}

// Helper CR
WII_FORCEINLINE void UpdateCRField(PPCContext* ctx, uint32_t fieldIndex, int32_t val1, int32_t val2) {
    uint32_t c = 0;
    if (val1 < val2) c |= 8;
    else if (val1 > val2) c |= 4;
    else c |= 2;
    if (ctx->xer & 0x80000000) c |= 1;
    ctx->SetCRField(fieldIndex, c);
}

WII_FORCEINLINE void UpdateCRFieldLogical(PPCContext* ctx, uint32_t fieldIndex, uint32_t val1, uint32_t val2) {
    uint32_t c = 0;
    if (val1 < val2) c |= 8;
    else if (val1 > val2) c |= 4;
    else c |= 2;
    if (ctx->xer & 0x80000000) c |= 1;
    ctx->SetCRField(fieldIndex, c);
}

WII_FORCEINLINE void UpdateCR0(PPCContext* ctx, uint32_t res) {
    uint32_t cr0 = 0;
    if ((int32_t)res < 0) cr0 |= 0x8;
    else if ((int32_t)res > 0) cr0 |= 0x4;
    else cr0 |= 0x2;
    if (ctx->xer & 0x80000000) cr0 |= 0x1;
    ctx->SetCRField(0, cr0);
}

WII_FORCEINLINE bool EvaluateCondition(PPCContext* ctx, uint32_t bo, uint32_t bi) {
    PumpInterruptsIfNeeded(ctx);
    bool ctrOk = true;
    if (!(bo & 4)) {
        ctx->ctr--;
        ctrOk = (bo & 2) ? (ctx->ctr == 0) : (ctx->ctr != 0);
    }
    bool condOk = true;
    if (!(bo & 16)) {
        bool bit = (ctx->cr >> (31 - bi)) & 1;
        condOk = (bo & 8) ? bit : !bit;
    }
    return ctrOk && condOk;
}

// Helper CR / XER / FP
WII_FORCEINLINE void UpdateCR1(PPCContext* ctx) {
    ctx->SetCRField(1, (ctx->fpscr >> 28) & 0xF);
}

WII_FORCEINLINE void SetXERCarry(PPCContext* ctx, bool carry) {
    if (carry) ctx->xer |= 0x20000000u;
    else       ctx->xer &= ~0x20000000u;
}

WII_FORCEINLINE bool GetXERCarry(const PPCContext* ctx) {
    return (ctx->xer & 0x20000000u) != 0;
}

inline void SetXEROverflow(PPCContext* ctx, bool ov) {
    if (ov) ctx->xer |= 0xC0000000u; // XER[SO] | XER[OV]
    else    ctx->xer &= ~0x40000000u;
}

inline bool CheckAddOverflow(int32_t a, int32_t b, int32_t res) {
    return ((a ^ res) & (b ^ res)) < 0;
}

inline bool CheckSubfOverflow(int32_t a, int32_t b, int32_t res) {
    // subf computes b - a
    return ((b ^ a) & (b ^ res)) < 0;
}

inline uint32_t PPC_sraw(PPCContext* ctx, uint32_t src, uint32_t sh) {
    int32_t sv = (int32_t)src;
    if (sh == 0) {
        SetXERCarry(ctx, false);
        return src;
    }
    if (sh >= 32) {
        SetXERCarry(ctx, sv < 0);
        return (sv < 0) ? 0xFFFFFFFFu : 0u;
    }
    uint32_t lowMask = (1u << sh) - 1u;
    SetXERCarry(ctx, (sv < 0) && ((src & lowMask) != 0));
    return (sv < 0) ? ~((~src) >> sh) : (src >> sh);
}

WII_FORCEINLINE uint32_t PPC_cntlzw(uint32_t val) {
#if defined(_MSC_VER)
    unsigned long idx = 0;
    return _BitScanReverse(&idx, val) ? (31u - (uint32_t)idx) : 32u;
#else
    return val ? (uint32_t)__builtin_clz(val) : 32u;
#endif
}

inline uint32_t PPC_divw(PPCContext* ctx, uint32_t ua, uint32_t ub, bool oe) {
    int32_t a = (int32_t)ua, b = (int32_t)ub;
    if (b == 0 || (a == INT32_MIN && b == -1)) {
        if (oe) SetXEROverflow(ctx, true);
        return 0u;
    }
    if (oe) SetXEROverflow(ctx, false);
    return (uint32_t)(a / b);
}

inline uint32_t PPC_divwu(PPCContext* ctx, uint32_t a, uint32_t b, bool oe) {
    if (b == 0) {
        if (oe) SetXEROverflow(ctx, true);
        return 0u;
    }
    if (oe) SetXEROverflow(ctx, false);
    return a / b;
}

inline void PPC_CROp(PPCContext* ctx, uint32_t crD, uint32_t crA, uint32_t crB, uint32_t xo10) {
    uint32_t bA = (ctx->cr >> (31 - crA)) & 1u;
    uint32_t bB = (ctx->cr >> (31 - crB)) & 1u;
    uint32_t res = 0;
    switch (xo10) {
        case 33:  res = (bA | bB) ^ 1u; break; // crnor
        case 129: res = bA & bB; break;        // crand
        case 193: res = bA ^ bB; break;        // crxor
        case 225: res = (bA & bB) ^ 1u; break; // crnand
        case 257: res = bA & (bB ^ 1u); break; // crandc
        case 289: res = (bA ^ bB) ^ 1u; break; // creqv
        case 417: res = bA | (bB ^ 1u); break; // crorc
        case 449: res = bA | bB; break;        // cror
        default:  return;
    }
    uint32_t bit = 31 - crD;
    ctx->cr = (ctx->cr & ~(1u << bit)) | (res << bit);
}

inline void PPC_Mcrf(PPCContext* ctx, uint32_t crfD, uint32_t crfS) {
    ctx->SetCRField(crfD, ctx->GetCRField(crfS));
}

inline void PPC_Mcrxr(PPCContext* ctx, uint32_t crfD) {
    ctx->SetCRField(crfD, (ctx->xer >> 28) & 0xFu);
    ctx->xer &= 0x0FFFFFFFu;
}

inline bool PPC_CheckTrap(uint32_t to, int32_t a, int32_t b) {
    if (to == 0) return false;
    uint32_t ua = (uint32_t)a, ub = (uint32_t)b;
    uint32_t mask = 0;
    if (a < b)   mask |= 16u;
    if (a > b)   mask |= 8u;
    if (a == b)  mask |= 4u;
    if (ua < ub) mask |= 2u;
    if (ua > ub) mask |= 1u;
    return (to & mask) != 0;
}

inline void PPC_Dcbz(uint32_t ea) {
    uint32_t line = ea & ~31u;
    if ((line & 0xFF000000u) == 0xCC000000u || (line & 0xFF000000u) == 0xCD000000u) return;
    if (g_Memory.GuestToHost(line, 32) != nullptr) {
        for (uint32_t i = 0; i < 8; ++i) {
            g_Memory.Write32(line + i * 4u, 0u);
        }
    }
}

WII_NOINLINE inline uint32_t PPC_GetSPRSlow(const PPCContext* ctx, uint32_t spr) {
    if (spr >= 912 && spr <= 919) return ctx->gqr[spr - 912].GetRaw();
    if (spr >= 528 && spr <= 543) return ctx->bat[spr - 528];
    switch (spr) {
        case 18:   return ctx->dsisr;
        case 19:   return ctx->dar;
        case 22:   return g_Memory.decArmed ? (uint32_t)((int64_t)g_Memory.decStartVal - (int64_t)(GetTimeBaseTicks() - g_Memory.decStartTb)) : ctx->dec;
        case 25:   return ctx->sdr1;
        case 26:   return ctx->srr0;
        case 27:   return ctx->srr1;
        case 268:  return (uint32_t)(GetTimeBaseTicks() & 0xFFFFFFFFu);
        case 269:  return (uint32_t)(GetTimeBaseTicks() >> 32);
        case 272: case 273: case 274: case 275:
                   return ctx->sprg[spr - 272];
        case 282:  return ctx->ear;
        case 287:  return 0x00087102u; // Broadway PPC 750CL PVR
        case 920:  return ctx->hid2;
        case 921:  return ctx->wpar;
        case 922:  return ctx->dmau;
        case 923:  return ctx->dmal;
        case 1008: return ctx->hid0;
        case 1009: return ctx->hid1;
        case 1011: return ctx->hid4;
        case 1017: return ctx->l2cr;
        default:   return 0u;
    }
}

WII_FORCEINLINE uint32_t PPC_GetSPR(const PPCContext* ctx, uint32_t spr) {
    if (spr == 8u) return ctx->lr;
    if (spr == 9u) return ctx->ctr;
    if (spr == 1u) return ctx->xer;
    return PPC_GetSPRSlow(ctx, spr);
}

WII_NOINLINE inline void PPC_SetSPRSlow(PPCContext* ctx, uint32_t spr, uint32_t val) {
    if (spr >= 912 && spr <= 919) { ctx->gqr[spr - 912].SetRaw(val); return; }
    if (spr >= 528 && spr <= 543) { ctx->bat[spr - 528] = val; return; }
    switch (spr) {
        case 18:   ctx->dsisr = val; break;
        case 19:   ctx->dar = val; break;
        case 22:
            ctx->dec = val;
            g_Memory.decStartTb = GetTimeBaseTicks();
            g_Memory.decStartVal = val;
            g_Memory.decArmed = ((int32_t)val >= 0);
            break;
        case 25:   ctx->sdr1 = val; break;
        case 26:   ctx->srr0 = val; break;
        case 27:   ctx->srr1 = val; break;
        case 272: case 273: case 274: case 275:
                   ctx->sprg[spr - 272] = val; break;
        case 282:  ctx->ear = val; break;
        case 920:  ctx->hid2 = val; break;
        case 921:  ctx->wpar = val & ~1u; g_Memory.wparCount = 0u; break;
        case 922:  ctx->dmau = val; break;
        case 923:  ctx->dmal = val; break;
        case 1008: ctx->hid0 = val; break;
        case 1009: ctx->hid1 = val; break;
        case 1011: ctx->hid4 = val; break;
        case 1017: ctx->l2cr = val; break;
        default:   break;
    }
}

WII_FORCEINLINE void PPC_SetSPR(PPCContext* ctx, uint32_t spr, uint32_t val) {
    if (spr == 8u) { ctx->lr = val; return; }
    if (spr == 9u) { ctx->ctr = val; return; }
    if (spr == 1u) { ctx->xer = val; return; }
    PPC_SetSPRSlow(ctx, spr, val);
}

inline void PPC_Lsw(PPCContext* ctx, uint32_t rD, uint32_t ea, uint32_t nb) {
    uint32_t reg = rD & 31u;
    uint32_t shift = 24;
    for (uint32_t i = 0; i < nb; ++i) {
        if (shift == 24) ctx->r[reg] = 0u;
        ctx->r[reg] |= ((uint32_t)g_Memory.Read8(ea + i)) << shift;
        if (shift == 0) {
            shift = 24;
            reg = (reg + 1u) & 31u;
        } else {
            shift -= 8;
        }
    }
}

inline void PPC_Stsw(PPCContext* ctx, uint32_t rS, uint32_t ea, uint32_t nb) {
    uint32_t reg = rS & 31u;
    uint32_t shift = 24;
    for (uint32_t i = 0; i < nb; ++i) {
        g_Memory.Write8(ea + i, (uint8_t)((ctx->r[reg] >> shift) & 0xFFu));
        if (shift == 0) {
            shift = 24;
            reg = (reg + 1u) & 31u;
        } else {
            shift -= 8;
        }
    }
}

inline void PPC_CompareFP(PPCContext* ctx, uint32_t crfD, double a, double b) {
    uint32_t c = (a < b) ? 8u : ((a > b) ? 4u : ((a == b) ? 2u : 1u));
    ctx->SetCRField(crfD, c);
    ctx->fpscr = (ctx->fpscr & ~0x0000F000u) | (c << 12);
}

inline void PPC_Fctiw(PPCContext* ctx, uint32_t fD, double v, bool roundZero) {
    double rv = roundZero ? std::trunc(v) : std::nearbyint(v);
    int32_t iv = (rv >= 2147483647.0) ? INT32_MAX : (rv <= -2147483648.0 || std::isnan(v)) ? INT32_MIN : (int32_t)rv;
    ctx->f[fD].u64 = 0xFFF8000000000000ull | (uint32_t)iv;
}

inline void PPC_Mtfsf(PPCContext* ctx, uint32_t fm, uint32_t val) {
    for (int i = 0; i < 8; ++i) {
        if (fm & (1u << (7 - i))) {
            uint32_t shift = (uint32_t)(28 - i * 4);
            ctx->fpscr = (ctx->fpscr & ~(0xFu << shift)) | (val & (0xFu << shift));
        }
    }
}

inline void PPC_Mtfsfi(PPCContext* ctx, uint32_t crfD, uint32_t imm) {
    uint32_t shift = 28 - (crfD & 7u) * 4;
    ctx->fpscr = (ctx->fpscr & ~(0xFu << shift)) | ((imm & 0xFu) << shift);
}

inline void PPC_Mcrfs(PPCContext* ctx, uint32_t crfD, uint32_t crfS) {
    uint32_t shift = 28 - (crfS & 7u) * 4;
    uint32_t field = (ctx->fpscr >> shift) & 0xFu;
    ctx->SetCRField(crfD & 7u, field);
    static constexpr uint32_t kClearMasks[8] = {
        0x9FF80000u, 0x0F800000u, 0x00070000u, 0x00000F00u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u
    };
    ctx->fpscr &= ~kClearMasks[crfS & 7u];
}

inline void SyncSingleFP(PairedSingle& reg, double val) {
    reg.d = val;
    float f = (float)val;
    reg.ps[0] = f;
    reg.ps[1] = f;
}

inline int32_t DecodeGqrScale(uint8_t s) {
    int8_t signed6 = (int8_t)(s << 2);
    return (int32_t)(signed6 >> 2);
}

// Helper globale per dequantizzare psq_l / psq_lu / psq_lx / psq_lux
inline void DequantizeLoad(PPCContext* ctx, uint32_t fD, uint32_t addr, bool w, uint32_t gqrIdx) {
    const auto& gqr = ctx->gqr[gqrIdx & 7u];
    float factor = std::ldexp(1.0f, -DecodeGqrScale(gqr.l_scale));

    auto ReadComponent = [&](uint32_t a) -> float {
        switch (gqr.l_type) {
            case 0: {
                uint32_t u = g_Memory.Read32(a);
                float f;
                std::memcpy(&f, &u, 4);
                return f;
            }
            case 4: return (float)g_Memory.Read8(a) * factor;
            case 5: return (float)g_Memory.Read16(a) * factor;
            case 6: return (float)(int8_t)g_Memory.Read8(a) * factor;
            case 7: return (float)(int16_t)g_Memory.Read16(a) * factor;
            default: return 0.0f;
        }
    };

    float p0 = ReadComponent(addr);
    ctx->f[fD].ps[0] = p0;
    if (!w) {
        uint32_t stride = (gqr.l_type == 0) ? 4u : ((gqr.l_type == 5 || gqr.l_type == 7) ? 2u : 1u);
        ctx->f[fD].ps[1] = ReadComponent(addr + stride);
    } else {
        ctx->f[fD].ps[1] = 1.0f;
    }
    ctx->f[fD].d = (double)p0;
}

// Helper globale per quantizzare psq_st / psq_stu / psq_stx / psq_stux
inline void QuantizeStore(PPCContext* ctx, uint32_t fS, uint32_t addr, bool w, uint32_t gqrIdx) {
    const auto& gqr = ctx->gqr[gqrIdx & 7u];
    float factor = std::ldexp(1.0f, DecodeGqrScale(gqr.s_scale));

    auto ClampI = [](float v, int32_t lo, int32_t hi) -> int32_t {
        if (v >= (float)hi) return hi;
        if (v <= (float)lo) return lo;
        return (int32_t)v;
    };

    auto WriteComponent = [&](uint32_t a, float val) {
        switch (gqr.s_type) {
            case 0: {
                uint32_t u;
                std::memcpy(&u, &val, 4);
                g_Memory.Write32(a, u);
                break;
            }
            case 4:
                g_Memory.Write8(a, (uint8_t)ClampI(val * factor, 0, 255));
                break;
            case 5:
                g_Memory.Write16(a, (uint16_t)ClampI(val * factor, 0, 65535));
                break;
            case 6:
                g_Memory.Write8(a, (uint8_t)(int8_t)ClampI(val * factor, -128, 127));
                break;
            case 7:
                g_Memory.Write16(a, (uint16_t)(int16_t)ClampI(val * factor, -32768, 32767));
                break;
            default:
                break;
        }
    };

    WriteComponent(addr, ctx->f[fS].ps[0]);
    if (!w) {
        uint32_t stride = (gqr.s_type == 0) ? 4u : ((gqr.s_type == 5 || gqr.s_type == 7) ? 2u : 1u);
        WriteComponent(addr + stride, ctx->f[fS].ps[1]);
    }
}

inline bool NativeWiiRuntime::Step(PPCContext* ctx, bool* outReturned, NativeWiiRuntime::SmallCallStack* interpCallStack,
                                   bool* outBranched, uint32_t preInstr, bool hasPreInstr) {
    if (outBranched) *outBranched = false;
    auto DispatchCallInLoop = [&](uint32_t target) -> uint32_t {
        if (interpCallStack) {
            if (!IsValidCodeTarget(target)) {
                static uint32_t s_badStepLogs = 0;
                if (s_badStepLogs < 32) {
                    ++s_badStepLogs;
                    const uint32_t sft = Read32(0x801B57ECu);
                    Log("[WARN] Branch indiretto non valido: target=" + HexStr(target) + " LR=" + HexStr(ctx->lr) +
                        " r3=" + HexStr(ctx->r[3]) + " r13=" + HexStr(ctx->r[13]) + " r1=" + HexStr(ctx->r[1]) +
                        " pc=" + HexStr(ctx->pc) + " activeTh=" + HexStr(activeGuestThread) +
                        " deliveringIrq=" + std::to_string(deliveringIrq ? 1 : 0) +
                        " s_firstTask=" + HexStr(sft));
                    if (sft >= 0x80000000u && (sft - 0x80000000u) + 0x30u < MEM1_SIZE) {
                        Log("  | task[0] next=" + HexStr(Read32(sft + 0)) +
                            " fn=" + HexStr(Read32(sft + 4)) +
                            " target=" + HexStr(Read32(sft + 8)) +
                            " period=" + HexStr(Read32(sft + 12)));
                    }
                }
                return 0;
            }
            uint8_t top = (target >> 24) & 0xF8;
            if (top == 0x80 || top == 0x00 || top == 0xC0 || top == 0xE0) {
                uint32_t idx = (target & (MEM1_SIZE - 1)) >> 2;
                if (idx < (MEM1_SIZE / 4) && dispatchTable[idx]) {
                    dispatchTable[idx](ctx);
                    return 0;
                }
            }
            if (target == MAGIC_IRQ_RETURN) {
                ctx->pc = MAGIC_IRQ_RETURN;
                return 0;
            }
            interpCallStack->push_back(ctx->lr);
            return target; // Tail-flattened into flat Step loop!
        }
        DispatchIndirectBranch(ctx, target);
        return 0;
    };

    if (!interpCallStack) {
        uint8_t top = (ctx->pc >> 24) & 0xF8;
        if (top == 0x80 || top == 0x00 || top == 0xC0 || top == 0xE0) {
            uint32_t idx = (ctx->pc & (MEM1_SIZE - 1)) >> 2;
            if (idx < (MEM1_SIZE / 4)) {
                auto func = dispatchTable[idx];
                if (func) {
                    func(ctx);
                    if (!rfiUnwind) ctx->pc = ctx->lr;
                    if (outReturned) *outReturned = true;
                    return true;
                }
            }
        }
    }

    uint32_t instr = hasPreInstr ? preInstr : Read32(ctx->pc);
    if (instr == 0) {
        ctx->pc += 4;
        return true;
    }

    uint32_t op = (instr >> 26) & 0x3F;
    uint32_t rD = (instr >> 21) & 0x1F;
    uint32_t rA = (instr >> 16) & 0x1F;
    uint32_t rB = (instr >> 11) & 0x1F;
    int16_t simm = (int16_t)(instr & 0xFFFF);
    uint16_t uimm = (uint16_t)(instr & 0xFFFF);
    uint32_t xo10 = (instr >> 1) & 0x3FF;
    bool rc = (instr & 1);

    uint32_t next_pc = ctx->pc + 4;

    switch (op) {
        case 3: // twi
            if (PPC_CheckTrap(rD, (int32_t)ctx->r[rA], (int32_t)simm)) {
                if (outReturned) *outReturned = true;
                return true;
            }
            break;
        case 14: // addi / li
            ctx->r[rD] = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            break;
        case 15: // addis / lis
            ctx->r[rD] = (rA == 0 ? 0 : ctx->r[rA]) + ((uint32_t)uimm << 16);
            break;
        case 17: // sc
            PPC_SystemCall(ctx, next_pc);
            break;
        case 18: { // b, bl, ba, bla
            int32_t li = (instr & 0x03FFFFFC);
            if (li & 0x02000000) li |= 0xFC000000;
            uint32_t target = (instr & 2) ? li : (ctx->pc + li);
            if (instr & 1) {
                ctx->lr = next_pc;
                if (IsValidCodeTarget(target) && IsIncompleteClz64Call(ctx->pc, target, [this](uint32_t a, uint32_t& w) {
                    if (!IsValidCodeTarget(a)) return false;
                    w = Read32(a); return true;
                })) {
                    UpdateCRField(ctx, 0, (int32_t)ctx->r[3], 0);
                    ctx->r[3] = CountLeadingZeros64(ctx->r[3], ctx->r[4]);
                    break;
                }
                if (target != next_pc) {
                    uint32_t flatTarget = DispatchCallInLoop(target);
                    if (rfiUnwind) { if (outReturned) *outReturned = true; return true; }
                    if (flatTarget != 0) { ctx->pc = flatTarget; return true; }
                    if (ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) { if (outReturned) *outReturned = true; return true; }
                    ctx->pc = next_pc;
                    return true;
                }
            } else {
                if (outBranched) *outBranched = true;
            }
            next_pc = target;
            break;
        }
        case 16: { // bc
            int32_t bd = (instr & 0xFFFC);
            if (bd & 0x8000) bd |= 0xFFFF0000;
            uint32_t target = (instr & 2) ? bd : (ctx->pc + bd);
            uint32_t bo = (instr >> 21) & 0x1F;
            uint32_t bi = (instr >> 16) & 0x1F;
            if (instr & 1) ctx->lr = next_pc;
            if (EvaluateCondition(ctx, bo, bi)) {
                if (instr & 1) {
                    if (target != next_pc) {
                        uint32_t flatTarget = DispatchCallInLoop(target);
                        if (rfiUnwind) { if (outReturned) *outReturned = true; return true; }
                        if (flatTarget != 0) { ctx->pc = flatTarget; return true; }
                        if (ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) { if (outReturned) *outReturned = true; return true; }
                        ctx->pc = next_pc;
                        return true;
                    }
                } else {
                    if (outBranched) *outBranched = true;
                }
                next_pc = target;
            }
            break;
        }
        case 19: {
            if (xo10 == 16) { // blr / bclr
                uint32_t bo = (instr >> 21) & 0x1F;
                uint32_t bi = (instr >> 16) & 0x1F;
                if (EvaluateCondition(ctx, bo, bi)) {
                    uint32_t target = ctx->lr;
                    if (instr & 1) {
                        ctx->lr = next_pc;
                        uint32_t flatTarget = DispatchCallInLoop(target);
                        if (rfiUnwind) { if (outReturned) *outReturned = true; return true; }
                        if (flatTarget != 0) { ctx->pc = flatTarget; return true; }
                        if (ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) { if (outReturned) *outReturned = true; return true; }
                        ctx->pc = next_pc;
                        return true;
                    }
                    if (interpCallStack && !interpCallStack->empty() && target != MAGIC_IRQ_RETURN) {
                        if (target == interpCallStack->back()) {
                            interpCallStack->pop_back();
                        } else {
                            for (size_t k = interpCallStack->size(); k > 0; --k) {
                                if ((*interpCallStack)[k - 1] == target) {
                                    interpCallStack->resize(k - 1);
                                    break;
                                }
                            }
                        }
                        next_pc = target;
                    } else {
                        if (outReturned) *outReturned = true;
                        next_pc = target;
                    }
                }
            } else if (xo10 == 528) { // bctr / bctrl
                uint32_t bo = (instr >> 21) & 0x1F;
                uint32_t bi = (instr >> 16) & 0x1F;
                if (instr & 1) ctx->lr = next_pc;
                if (EvaluateCondition(ctx, bo, bi)) {
                    uint32_t target = ctx->ctr;
                    if (instr & 1) {
                        uint32_t flatTarget = DispatchCallInLoop(target);
                        if (rfiUnwind) { if (outReturned) *outReturned = true; return true; }
                        if (flatTarget != 0) { ctx->pc = flatTarget; return true; }
                        if (ctx->pc == 0 || ctx->pc == MAGIC_IRQ_RETURN) { if (outReturned) *outReturned = true; return true; }
                        ctx->pc = next_pc;
                        return true;
                    }
                    if (outBranched) *outBranched = true;
                    next_pc = target;
                }
            } else if (xo10 == 0) { // mcrf
                PPC_Mcrf(ctx, (instr >> 23) & 7u, (instr >> 18) & 7u);
            } else if (xo10 == 50) { // rfi
                PPC_HandleRfi(ctx);
                next_pc = ctx->pc;
                if (ctx->pc == MAGIC_IRQ_RETURN || ctx->pc == 0 || rfiUnwind) {
                    if (outReturned) *outReturned = true;
                    return true;
                }
                break;
            } else if (xo10 == 150) { // isync
                // barrier nop
            } else if (xo10 == 33 || xo10 == 129 || xo10 == 193 || xo10 == 225 ||
                       xo10 == 257 || xo10 == 289 || xo10 == 417 || xo10 == 449) {
                PPC_CROp(ctx, rD, rA, rB, xo10);
            }
            break;
        }
        case 21: { // rlwinm
            uint32_t sh = (instr >> 11) & 0x1F;
            uint32_t mb = (instr >> 6) & 0x1F;
            uint32_t me = (instr >> 1) & 0x1F;
            ctx->r[rA] = PPC_rlwinm(ctx->r[rD], sh, mb, me);
            if (rc) UpdateCR0(ctx, ctx->r[rA]);
            break;
        }
        case 20: { // rlwimi
            uint32_t sh = (instr >> 11) & 0x1F;
            uint32_t mb = (instr >> 6) & 0x1F;
            uint32_t me = (instr >> 1) & 0x1F;
            ctx->r[rA] = PPC_rlwimi(ctx->r[rA], ctx->r[rD], sh, mb, me);
            if (rc) UpdateCR0(ctx, ctx->r[rA]);
            break;
        }
        case 23: { // rlwnm
            uint32_t mb = (instr >> 6) & 0x1F;
            uint32_t me = (instr >> 1) & 0x1F;
            ctx->r[rA] = PPC_rlwinm(ctx->r[rD], ctx->r[rB] & 31, mb, me);
            if (rc) UpdateCR0(ctx, ctx->r[rA]);
            break;
        }
        case 24: // ori
            ctx->r[rA] = ctx->r[rD] | uimm;
            break;
        case 25: // oris
            ctx->r[rA] = ctx->r[rD] | ((uint32_t)uimm << 16);
            break;
        case 26: // xori
            ctx->r[rA] = ctx->r[rD] ^ uimm;
            break;
        case 27: // xoris
            ctx->r[rA] = ctx->r[rD] ^ ((uint32_t)uimm << 16);
            break;
        case 28: // andi.
            ctx->r[rA] = ctx->r[rD] & uimm;
            UpdateCR0(ctx, ctx->r[rA]);
            break;
        case 29: // andis.
            ctx->r[rA] = ctx->r[rD] & ((uint32_t)uimm << 16);
            UpdateCR0(ctx, ctx->r[rA]);
            break;
        case 10: { // cmpli
            uint32_t crfD = (instr >> 23) & 7;
            UpdateCRFieldLogical(ctx, crfD, ctx->r[rA], uimm);
            break;
        }
        case 11: { // cmpi
            uint32_t crfD = (instr >> 23) & 7;
            UpdateCRField(ctx, crfD, (int32_t)ctx->r[rA], (int32_t)simm);
            break;
        }
        case 7: // mulli
            ctx->r[rD] = (uint32_t)((int32_t)ctx->r[rA] * (int32_t)simm);
            break;
        case 8: { // subfic
            uint64_t res64 = (uint64_t)(uint32_t)(int32_t)simm + (uint64_t)(uint32_t)(~ctx->r[rA]) + 1ull;
            ctx->r[rD] = (uint32_t)res64;
            SetXERCarry(ctx, (res64 >> 32) != 0);
            break;
        }
        case 12: // addic
        case 13: { // addic.
            uint64_t res64 = (uint64_t)ctx->r[rA] + (uint64_t)(uint32_t)(int32_t)simm;
            ctx->r[rD] = (uint32_t)res64;
            SetXERCarry(ctx, (res64 >> 32) != 0);
            if (op == 13) UpdateCR0(ctx, ctx->r[rD]);
            break;
        }
        case 32: { // lwz
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            ctx->r[rD] = Read32(ea);
            break;
        }
        case 33: { // lwzu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            ctx->r[rD] = Read32(ea);
            ctx->r[rA] = ea;
            break;
        }
        case 36: { // stw
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            Write32(ea, ctx->r[rD]);
            break;
        }
        case 37: { // stwu
            uint32_t val = ctx->r[rD];
            ctx->r[rA] += (int32_t)simm;
            Write32(ctx->r[rA], val);
            break;
        }
        case 34: { // lbz
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            ctx->r[rD] = Read8(ea);
            break;
        }
        case 35: { // lbzu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            ctx->r[rD] = Read8(ea);
            ctx->r[rA] = ea;
            break;
        }
        case 38: { // stb
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            Write8(ea, (uint8_t)ctx->r[rD]);
            break;
        }
        case 39: { // stbu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            Write8(ea, (uint8_t)ctx->r[rD]);
            ctx->r[rA] = ea;
            break;
        }
        case 40: { // lhz
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            ctx->r[rD] = Read16(ea);
            break;
        }
        case 41: { // lhzu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            ctx->r[rD] = Read16(ea);
            ctx->r[rA] = ea;
            break;
        }
        case 42: { // lha
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            ctx->r[rD] = (uint32_t)(int32_t)(int16_t)Read16(ea);
            break;
        }
        case 43: { // lhau
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            ctx->r[rD] = (uint32_t)(int32_t)(int16_t)Read16(ea);
            ctx->r[rA] = ea;
            break;
        }
        case 44: { // sth
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            Write16(ea, (uint16_t)ctx->r[rD]);
            break;
        }
        case 45: { // sthu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            Write16(ea, (uint16_t)ctx->r[rD]);
            ctx->r[rA] = ea;
            break;
        }
        case 46: { // lmw
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            for (uint32_t reg = rD; reg < 32; ++reg) {
                ctx->r[reg] = Read32(ea);
                ea += 4;
            }
            break;
        }
        case 47: { // stmw
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            for (uint32_t reg = rD; reg < 32; ++reg) {
                Write32(ea, ctx->r[reg]);
                ea += 4;
            }
            break;
        }
        case 48: { // lfs
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            uint32_t u = Read32(ea);
            float f;
            std::memcpy(&f, &u, 4);
            SyncSingleFP(ctx->f[rD], (double)f);
            break;
        }
        case 49: { // lfsu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            uint32_t u = Read32(ea);
            float f;
            std::memcpy(&f, &u, 4);
            SyncSingleFP(ctx->f[rD], (double)f);
            ctx->r[rA] = ea;
            break;
        }
        case 50: { // lfd
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            uint64_t hi = Read32(ea);
            uint64_t lo = Read32(ea + 4);
            ctx->f[rD].u64 = (hi << 32) | lo;
            ctx->f[rD].ps[0] = (float)ctx->f[rD].d;
            ctx->f[rD].ps[1] = ctx->f[rD].ps[0];
            break;
        }
        case 51: { // lfdu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            uint64_t hi = Read32(ea);
            uint64_t lo = Read32(ea + 4);
            ctx->f[rD].u64 = (hi << 32) | lo;
            ctx->f[rD].ps[0] = (float)ctx->f[rD].d;
            ctx->f[rD].ps[1] = ctx->f[rD].ps[0];
            ctx->r[rA] = ea;
            break;
        }
        case 52: { // stfs
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            float f = (float)ctx->f[rD].d;
            uint32_t u;
            std::memcpy(&u, &f, 4);
            Write32(ea, u);
            break;
        }
        case 53: { // stfsu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            float f = (float)ctx->f[rD].d;
            uint32_t u;
            std::memcpy(&u, &f, 4);
            Write32(ea, u);
            ctx->r[rA] = ea;
            break;
        }
        case 54: { // stfd
            uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + (int32_t)simm;
            Write32(ea, (uint32_t)(ctx->f[rD].u64 >> 32));
            Write32(ea + 4, (uint32_t)ctx->f[rD].u64);
            break;
        }
        case 55: { // stfdu
            uint32_t ea = ctx->r[rA] + (int32_t)simm;
            Write32(ea, (uint32_t)(ctx->f[rD].u64 >> 32));
            Write32(ea + 4, (uint32_t)ctx->f[rD].u64);
            ctx->r[rA] = ea;
            break;
        }
        case 56: { // psq_l
            bool w = (instr >> 15) & 1;
            uint32_t gqrIdx = (instr >> 12) & 7;
            int16_t d = (int16_t)(instr & 0xFFF);
            if (d & 0x800) d |= 0xF000;
            DequantizeLoad(ctx, rD, (rA == 0 ? 0 : ctx->r[rA]) + d, w, gqrIdx);
            break;
        }
        case 57: { // psq_lu
            bool w = (instr >> 15) & 1;
            uint32_t gqrIdx = (instr >> 12) & 7;
            int16_t d = (int16_t)(instr & 0xFFF);
            if (d & 0x800) d |= 0xF000;
            uint32_t ea = ctx->r[rA] + d;
            DequantizeLoad(ctx, rD, ea, w, gqrIdx);
            ctx->r[rA] = ea;
            break;
        }
        case 60: { // psq_st
            bool w = (instr >> 15) & 1;
            uint32_t gqrIdx = (instr >> 12) & 7;
            int16_t d = (int16_t)(instr & 0xFFF);
            if (d & 0x800) d |= 0xF000;
            QuantizeStore(ctx, rD, (rA == 0 ? 0 : ctx->r[rA]) + d, w, gqrIdx);
            break;
        }
        case 61: { // psq_stu
            bool w = (instr >> 15) & 1;
            uint32_t gqrIdx = (instr >> 12) & 7;
            int16_t d = (int16_t)(instr & 0xFFF);
            if (d & 0x800) d |= 0xF000;
            uint32_t ea = ctx->r[rA] + d;
            QuantizeStore(ctx, rD, ea, w, gqrIdx);
            ctx->r[rA] = ea;
            break;
        }
        case 31: {
            switch (xo10) {
                case 0: { // cmp
                    uint32_t crfD = (instr >> 23) & 7;
                    UpdateCRField(ctx, crfD, (int32_t)ctx->r[rA], (int32_t)ctx->r[rB]);
                    break;
                }
                case 32: { // cmpl
                    uint32_t crfD = (instr >> 23) & 7;
                    UpdateCRFieldLogical(ctx, crfD, ctx->r[rA], ctx->r[rB]);
                    break;
                }
                case 4: // tw
                    if (PPC_CheckTrap(rD, (int32_t)ctx->r[rA], (int32_t)ctx->r[rB])) {
                        if (outReturned) *outReturned = true;
                        return true;
                    }
                    break;
                case 266: // add
                case 778: { // addo
                    uint32_t a = ctx->r[rA], b = ctx->r[rB], res = a + b;
                    if (xo10 == 778) SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, (int32_t)b, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 10:  // addc
                case 522: { // addco
                    uint32_t a = ctx->r[rA], b = ctx->r[rB];
                    uint64_t res64 = (uint64_t)a + (uint64_t)b;
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 522) SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, (int32_t)b, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 138: // adde
                case 650: { // addeo
                    uint32_t a = ctx->r[rA], b = ctx->r[rB];
                    uint64_t res64 = (uint64_t)a + (uint64_t)b + (GetXERCarry(ctx) ? 1ull : 0ull);
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 650) SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, (int32_t)b, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 202: // addze
                case 714: { // addzeo
                    uint32_t a = ctx->r[rA];
                    uint64_t res64 = (uint64_t)a + (GetXERCarry(ctx) ? 1ull : 0ull);
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 714) SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, 0, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 234: // addme
                case 746: { // addmeo
                    uint32_t a = ctx->r[rA];
                    uint64_t res64 = (uint64_t)a + 0xFFFFFFFFull + (GetXERCarry(ctx) ? 1ull : 0ull);
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 746) SetXEROverflow(ctx, CheckAddOverflow((int32_t)a, -1, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 40:  // subf
                case 552: { // subfo
                    uint32_t a = ctx->r[rA], b = ctx->r[rB], res = b - a;
                    if (xo10 == 552) SetXEROverflow(ctx, CheckSubfOverflow((int32_t)a, (int32_t)b, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 8:   // subfc
                case 520: { // subfco
                    uint32_t na = ~ctx->r[rA], b = ctx->r[rB];
                    uint64_t res64 = (uint64_t)b + (uint64_t)na + 1ull;
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 520) SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, (int32_t)b, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 136: // subfe
                case 648: { // subfeo
                    uint32_t na = ~ctx->r[rA], b = ctx->r[rB];
                    uint64_t res64 = (uint64_t)b + (uint64_t)na + (GetXERCarry(ctx) ? 1ull : 0ull);
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 648) SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, (int32_t)b, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 200: // subfze
                case 712: { // subfzeo
                    uint32_t na = ~ctx->r[rA];
                    uint64_t res64 = (uint64_t)na + (GetXERCarry(ctx) ? 1ull : 0ull);
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 712) SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, 0, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 232: // subfme
                case 744: { // subfmeo
                    uint32_t na = ~ctx->r[rA];
                    uint64_t res64 = (uint64_t)na + 0xFFFFFFFFull + (GetXERCarry(ctx) ? 1ull : 0ull);
                    uint32_t res = (uint32_t)res64;
                    SetXERCarry(ctx, (res64 >> 32) != 0);
                    if (xo10 == 744) SetXEROverflow(ctx, CheckAddOverflow((int32_t)na, -1, (int32_t)res));
                    ctx->r[rD] = res;
                    if (rc) UpdateCR0(ctx, res);
                    break;
                }
                case 104: // neg
                case 616: { // nego
                    int32_t sv = (int32_t)ctx->r[rA];
                    if (xo10 == 616) SetXEROverflow(ctx, sv == INT32_MIN);
                    ctx->r[rD] = (sv == INT32_MIN) ? (uint32_t)INT32_MIN : (uint32_t)(-sv);
                    if (rc) UpdateCR0(ctx, ctx->r[rD]);
                    break;
                }
                case 235: // mullw
                case 747: { // mullwo
                    int64_t p = (int64_t)(int32_t)ctx->r[rA] * (int64_t)(int32_t)ctx->r[rB];
                    if (xo10 == 747) SetXEROverflow(ctx, p < INT32_MIN || p > INT32_MAX);
                    ctx->r[rD] = (uint32_t)(int32_t)p;
                    if (rc) UpdateCR0(ctx, ctx->r[rD]);
                    break;
                }
                case 75: { // mulhw
                    int64_t p = (int64_t)(int32_t)ctx->r[rA] * (int64_t)(int32_t)ctx->r[rB];
                    ctx->r[rD] = (uint32_t)((uint64_t)p >> 32);
                    if (rc) UpdateCR0(ctx, ctx->r[rD]);
                    break;
                }
                case 11: { // mulhwu
                    uint64_t p = (uint64_t)ctx->r[rA] * (uint64_t)ctx->r[rB];
                    ctx->r[rD] = (uint32_t)(p >> 32);
                    if (rc) UpdateCR0(ctx, ctx->r[rD]);
                    break;
                }
                case 491:  // divw
                case 1003: // divwo
                    ctx->r[rD] = PPC_divw(ctx, ctx->r[rA], ctx->r[rB], xo10 == 1003);
                    if (rc) UpdateCR0(ctx, ctx->r[rD]);
                    break;
                case 459: // divwu
                case 971: // divwuo
                    ctx->r[rD] = PPC_divwu(ctx, ctx->r[rA], ctx->r[rB], xo10 == 971);
                    if (rc) UpdateCR0(ctx, ctx->r[rD]);
                    break;
                case 444: // or / mr
                    ctx->r[rA] = ctx->r[rD] | ctx->r[rB];
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 412: // orc
                    ctx->r[rA] = ctx->r[rD] | (~ctx->r[rB]);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 28: // and
                    ctx->r[rA] = ctx->r[rD] & ctx->r[rB];
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 60: // andc
                    ctx->r[rA] = ctx->r[rD] & (~ctx->r[rB]);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 316: // xor
                    ctx->r[rA] = ctx->r[rD] ^ ctx->r[rB];
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 284: // eqv
                    ctx->r[rA] = ~(ctx->r[rD] ^ ctx->r[rB]);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 124: // nor
                    ctx->r[rA] = ~(ctx->r[rD] | ctx->r[rB]);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 476: // nand
                    ctx->r[rA] = ~(ctx->r[rD] & ctx->r[rB]);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 24: { // slw
                    uint32_t sh = ctx->r[rB] & 0x3F;
                    ctx->r[rA] = (sh < 32) ? (ctx->r[rD] << sh) : 0;
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                }
                case 536: { // srw
                    uint32_t sh = ctx->r[rB] & 0x3F;
                    ctx->r[rA] = (sh < 32) ? (ctx->r[rD] >> sh) : 0;
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                }
                case 792: // sraw
                    ctx->r[rA] = PPC_sraw(ctx, ctx->r[rD], ctx->r[rB] & 0x3Fu);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 824: // srawi
                    ctx->r[rA] = PPC_sraw(ctx, ctx->r[rD], (instr >> 11) & 0x1Fu);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 954: // extsb
                    ctx->r[rA] = (uint32_t)(int32_t)(int8_t)ctx->r[rD];
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 922: // extsh
                    ctx->r[rA] = (uint32_t)(int32_t)(int16_t)ctx->r[rD];
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 20: { // lwarx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    ctx->r[rD] = Read32(ea);
                    ctx->reserveAddr = ea;
                    ctx->reserved = true;
                    break;
                }
                case 23: // lwzx
                case 310: { // eciwx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    ctx->r[rD] = Read32(ea);
                    break;
                }
                case 55: { // lwzux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    ctx->r[rD] = Read32(ea);
                    ctx->r[rA] = ea;
                    break;
                }
                case 150: { // stwcx.
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write32(ea, ctx->r[rD]);
                    ctx->reserved = false;
                    ctx->SetCRField(0, (ctx->xer & 0x80000000u) ? 0x3u : 0x2u);
                    break;
                }
                case 151: // stwx
                case 438: { // ecowx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write32(ea, ctx->r[rD]);
                    break;
                }
                case 183: { // stwux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    Write32(ea, ctx->r[rD]);
                    ctx->r[rA] = ea;
                    break;
                }
                case 87: { // lbzx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    ctx->r[rD] = Read8(ea);
                    break;
                }
                case 119: { // lbzux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    ctx->r[rD] = Read8(ea);
                    ctx->r[rA] = ea;
                    break;
                }
                case 215: { // stbx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write8(ea, (uint8_t)ctx->r[rD]);
                    break;
                }
                case 247: { // stbux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    Write8(ea, (uint8_t)ctx->r[rD]);
                    ctx->r[rA] = ea;
                    break;
                }
                case 279: { // lhzx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    ctx->r[rD] = Read16(ea);
                    break;
                }
                case 311: { // lhzux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    ctx->r[rD] = Read16(ea);
                    ctx->r[rA] = ea;
                    break;
                }
                case 343: { // lhax
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    ctx->r[rD] = (uint32_t)(int32_t)(int16_t)Read16(ea);
                    break;
                }
                case 375: { // lhaux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    ctx->r[rD] = (uint32_t)(int32_t)(int16_t)Read16(ea);
                    ctx->r[rA] = ea;
                    break;
                }
                case 407: { // sthx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write16(ea, (uint16_t)ctx->r[rD]);
                    break;
                }
                case 439: { // sthux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    Write16(ea, (uint16_t)ctx->r[rD]);
                    ctx->r[rA] = ea;
                    break;
                }
                case 535: { // lfsx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    uint32_t u = Read32(ea);
                    float f; std::memcpy(&f, &u, 4);
                    SyncSingleFP(ctx->f[rD], (double)f);
                    break;
                }
                case 567: { // lfsux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    uint32_t u = Read32(ea);
                    float f; std::memcpy(&f, &u, 4);
                    SyncSingleFP(ctx->f[rD], (double)f);
                    ctx->r[rA] = ea;
                    break;
                }
                case 599: { // lfdx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    uint64_t hi = Read32(ea), lo = Read32(ea + 4);
                    ctx->f[rD].u64 = (hi << 32) | lo;
                    ctx->f[rD].ps[0] = (float)ctx->f[rD].d;
                    ctx->f[rD].ps[1] = ctx->f[rD].ps[0];
                    break;
                }
                case 631: { // lfdux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    uint64_t hi = Read32(ea), lo = Read32(ea + 4);
                    ctx->f[rD].u64 = (hi << 32) | lo;
                    ctx->f[rD].ps[0] = (float)ctx->f[rD].d;
                    ctx->f[rD].ps[1] = ctx->f[rD].ps[0];
                    ctx->r[rA] = ea;
                    break;
                }
                case 663: { // stfsx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    float f = (float)ctx->f[rD].d;
                    uint32_t u; std::memcpy(&u, &f, 4);
                    Write32(ea, u);
                    break;
                }
                case 695: { // stfsux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    float f = (float)ctx->f[rD].d;
                    uint32_t u; std::memcpy(&u, &f, 4);
                    Write32(ea, u);
                    ctx->r[rA] = ea;
                    break;
                }
                case 727: { // stfdx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write32(ea, (uint32_t)(ctx->f[rD].u64 >> 32));
                    Write32(ea + 4, (uint32_t)ctx->f[rD].u64);
                    break;
                }
                case 759: { // stfdux
                    uint32_t ea = ctx->r[rA] + ctx->r[rB];
                    Write32(ea, (uint32_t)(ctx->f[rD].u64 >> 32));
                    Write32(ea + 4, (uint32_t)ctx->f[rD].u64);
                    ctx->r[rA] = ea;
                    break;
                }
                case 983: { // stfiwx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write32(ea, (uint32_t)ctx->f[rD].u64);
                    break;
                }
                case 790: { // lhbrx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    uint16_t v = Read16(ea);
                    ctx->r[rD] = WII_BYTESWAP16(v);
                    break;
                }
                case 534: { // lwbrx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    uint32_t v = Read32(ea);
                    ctx->r[rD] = WII_BYTESWAP32(v);
                    break;
                }
                case 918: { // sthbrx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write16(ea, WII_BYTESWAP16((uint16_t)ctx->r[rD]));
                    break;
                }
                case 662: { // stwbrx
                    uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                    Write32(ea, WII_BYTESWAP32(ctx->r[rD]));
                    break;
                }
                case 533: // lswx
                    PPC_Lsw(ctx, rD, (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB], ctx->xer & 0x7Fu);
                    break;
                case 597: // lswi
                    PPC_Lsw(ctx, rD, (rA == 0 ? 0 : ctx->r[rA]), rB ? rB : 32u);
                    break;
                case 661: // stswx
                    PPC_Stsw(ctx, rD, (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB], ctx->xer & 0x7Fu);
                    break;
                case 725: // stswi
                    PPC_Stsw(ctx, rD, (rA == 0 ? 0 : ctx->r[rA]), rB ? rB : 32u);
                    break;
                case 371: // mftb / mftbu
                case 339: // mfspr
                    ctx->r[rD] = PPC_GetSPR(ctx, (rB << 5) | rA);
                    break;
                case 467: // mtspr
                    PPC_SetSPR(ctx, (rB << 5) | rA, ctx->r[rD]);
                    break;
                case 83: // mfmsr
                    ctx->r[rD] = ctx->msr;
                    break;
                case 146: // mtmsr
                    PPC_SetMSR(ctx, ctx->r[rD]);
                    if (ConsumeWokeFromIdle(ctx)) {
                        if (ctx->pc == MAGIC_IRQ_RETURN || ctx->pc == 0) {
                            if (outReturned) *outReturned = true;
                            return true;
                        }
                        if (interpCallStack) {
                            for (size_t k = interpCallStack->size(); k > 0; --k) {
                                if ((*interpCallStack)[k - 1] == ctx->pc) {
                                    interpCallStack->resize(k - 1);
                                    break;
                                }
                            }
                        }
                        next_pc = ctx->pc;
                    }
                    break;
                case 210: // mtsr
                    ctx->sr[rA & 15u] = ctx->r[rD];
                    break;
                case 242: // mtsrin
                    ctx->sr[(ctx->r[rB] >> 28) & 15u] = ctx->r[rD];
                    break;
                case 595: // mfsr
                    ctx->r[rD] = ctx->sr[rA & 15u];
                    break;
                case 659: // mfsrin
                    ctx->r[rD] = ctx->sr[(ctx->r[rB] >> 28) & 15u];
                    break;
                case 19: // mfcr
                    ctx->r[rD] = ctx->cr;
                    break;
                case 144: { // mtcrf
                    uint32_t crm = (instr >> 12) & 0xFF;
                    for (int i = 0; i < 8; ++i) {
                        if (crm & (1 << (7 - i))) {
                            ctx->SetCRField(i, (ctx->r[rD] >> (28 - i * 4)) & 0xF);
                        }
                    }
                    break;
                }
                case 512: // mcrxr
                    PPC_Mcrxr(ctx, (instr >> 23) & 7u);
                    break;
                case 26: // cntlzw
                    ctx->r[rA] = PPC_cntlzw(ctx->r[rD]);
                    if (rc) UpdateCR0(ctx, ctx->r[rA]);
                    break;
                case 1014: // dcbz
                    PPC_Dcbz((rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB]);
                    break;
                case 982: // icbi
                    jit.InvalidateRange((rA == 0 ? 0u : ctx->r[rA]) + ctx->r[rB]);
                    break;
                case 54: case 86: case 246: case 278: case 306: case 370:
                case 470: case 566: case 598: case 758: case 854: case 978:
                case 1010:
                    // cache / sync / tlb nops
                    break;
                default: {
                    static uint32_t s_unh31 = 0;
                    if (s_unh31++ < 16) Log("[UNHANDLED-OP31] pc=" + HexStr(ctx->pc) + " instr=" + HexStr(instr) + " xo10=" + std::to_string(xo10));
                    break;
                }
            }
            break;
        }
        case 4: { // Paired-Single SIMD + Indexed PSQ
            uint32_t fC = (instr >> 6) & 0x1F;
            uint32_t xo5 = (instr >> 1) & 0x1F;
            uint32_t xo6 = (instr >> 1) & 0x3F;
            auto SetPS = [&](float p0, float p1) {
                ctx->f[rD].ps[0] = p0;
                ctx->f[rD].ps[1] = p1;
                ctx->f[rD].d = (double)p0;
                if (rc) UpdateCR1(ctx);
            };
            if (xo6 == 6 || xo6 == 38) { // psq_lx / psq_lux
                bool w = (instr >> 10) & 1; uint32_t iGqr = (instr >> 7) & 7;
                uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                DequantizeLoad(ctx, rD, ea, w, iGqr);
                if (xo6 == 38) ctx->r[rA] = ea;
            } else if (xo6 == 7 || xo6 == 39) { // psq_stx / psq_stux
                bool w = (instr >> 10) & 1; uint32_t iGqr = (instr >> 7) & 7;
                uint32_t ea = (rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB];
                QuantizeStore(ctx, rD, ea, w, iGqr);
                if (xo6 == 39) ctx->r[rA] = ea;
            } else if (xo10 == 0 || xo10 == 32) { // ps_cmpu0 / ps_cmpo0
                uint32_t crfD = (instr >> 23) & 7; float a = ctx->f[rA].ps[0], b = ctx->f[rB].ps[0];
                ctx->SetCRField(crfD, (a < b) ? 8u : (a > b) ? 4u : (a == b) ? 2u : 1u);
            } else if (xo10 == 64 || xo10 == 96) { // ps_cmpu1 / ps_cmpo1
                uint32_t crfD = (instr >> 23) & 7; float a = ctx->f[rA].ps[1], b = ctx->f[rB].ps[1];
                ctx->SetCRField(crfD, (a < b) ? 8u : (a > b) ? 4u : (a == b) ? 2u : 1u);
            } else if (xo10 == 40) { // ps_neg
                SetPS(-ctx->f[rB].ps[0], -ctx->f[rB].ps[1]);
            } else if (xo10 == 72) { // ps_mr
                SetPS(ctx->f[rB].ps[0], ctx->f[rB].ps[1]);
            } else if (xo10 == 136) { // ps_nabs
                SetPS(-std::fabs(ctx->f[rB].ps[0]), -std::fabs(ctx->f[rB].ps[1]));
            } else if (xo10 == 264) { // ps_abs
                SetPS(std::fabs(ctx->f[rB].ps[0]), std::fabs(ctx->f[rB].ps[1]));
            } else if (xo10 == 528) { // ps_merge00
                SetPS(ctx->f[rA].ps[0], ctx->f[rB].ps[0]);
            } else if (xo10 == 560) { // ps_merge01
                SetPS(ctx->f[rA].ps[0], ctx->f[rB].ps[1]);
            } else if (xo10 == 592) { // ps_merge10
                SetPS(ctx->f[rA].ps[1], ctx->f[rB].ps[0]);
            } else if (xo10 == 624) { // ps_merge11
                SetPS(ctx->f[rA].ps[1], ctx->f[rB].ps[1]);
            } else if (xo10 == 1014) { // dcbz_l
                PPC_Dcbz((rA == 0 ? 0 : ctx->r[rA]) + ctx->r[rB]);
            } else {
                switch (xo5) {
                    case 10: SetPS(ctx->f[rA].ps[0] + ctx->f[rB].ps[1], ctx->f[fC].ps[1]); break; // ps_sum0
                    case 11: SetPS(ctx->f[fC].ps[0], ctx->f[rA].ps[0] + ctx->f[rB].ps[1]); break; // ps_sum1
                    case 12: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[0], ctx->f[rA].ps[1]*ctx->f[fC].ps[0]); break; // ps_muls0
                    case 13: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[1], ctx->f[rA].ps[1]*ctx->f[fC].ps[1]); break; // ps_muls1
                    case 14: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[0] + ctx->f[rB].ps[0], ctx->f[rA].ps[1]*ctx->f[fC].ps[0] + ctx->f[rB].ps[1]); break; // ps_madds0
                    case 15: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[1] + ctx->f[rB].ps[0], ctx->f[rA].ps[1]*ctx->f[fC].ps[1] + ctx->f[rB].ps[1]); break; // ps_madds1
                    case 18: SetPS(ctx->f[rA].ps[0]/ctx->f[rB].ps[0], ctx->f[rA].ps[1]/ctx->f[rB].ps[1]); break; // ps_div
                    case 20: SetPS(ctx->f[rA].ps[0]-ctx->f[rB].ps[0], ctx->f[rA].ps[1]-ctx->f[rB].ps[1]); break; // ps_sub
                    case 21: SetPS(ctx->f[rA].ps[0]+ctx->f[rB].ps[0], ctx->f[rA].ps[1]+ctx->f[rB].ps[1]); break; // ps_add
                    case 23: SetPS(ctx->f[rA].ps[0]>=0.0f ? ctx->f[fC].ps[0] : ctx->f[rB].ps[0], ctx->f[rA].ps[1]>=0.0f ? ctx->f[fC].ps[1] : ctx->f[rB].ps[1]); break; // ps_sel
                    case 24: SetPS(1.0f/ctx->f[rB].ps[0], 1.0f/ctx->f[rB].ps[1]); break; // ps_res
                    case 25: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[0], ctx->f[rA].ps[1]*ctx->f[fC].ps[1]); break; // ps_mul
                    case 26: SetPS(1.0f/std::sqrt(ctx->f[rB].ps[0]), 1.0f/std::sqrt(ctx->f[rB].ps[1])); break; // ps_rsqrte
                    case 28: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[0] - ctx->f[rB].ps[0], ctx->f[rA].ps[1]*ctx->f[fC].ps[1] - ctx->f[rB].ps[1]); break; // ps_msub
                    case 29: SetPS(ctx->f[rA].ps[0]*ctx->f[fC].ps[0] + ctx->f[rB].ps[0], ctx->f[rA].ps[1]*ctx->f[fC].ps[1] + ctx->f[rB].ps[1]); break; // ps_madd
                    case 30: SetPS(-(ctx->f[rA].ps[0]*ctx->f[fC].ps[0] - ctx->f[rB].ps[0]), -(ctx->f[rA].ps[1]*ctx->f[fC].ps[1] - ctx->f[rB].ps[1])); break; // ps_nmsub
                    case 31: SetPS(-(ctx->f[rA].ps[0]*ctx->f[fC].ps[0] + ctx->f[rB].ps[0]), -(ctx->f[rA].ps[1]*ctx->f[fC].ps[1] + ctx->f[rB].ps[1])); break; // ps_nmadd
                    default: {
                        static uint32_t s_unh4 = 0;
                        if (s_unh4++ < 16) Log("[UNHANDLED-OP4] pc=" + HexStr(ctx->pc) + " instr=" + HexStr(instr) + " xo5=" + std::to_string(xo5));
                        break;
                    }
                }
            }
            break;
        }
        case 59: { // single-precision fp ops (calcolati in double per PowerPC ISA e arrotondati a float)
            uint32_t fC = (instr >> 6) & 0x1F;
            uint32_t xo5 = (instr >> 1) & 0x1F;
            float res = (float)ctx->f[rD].d;
            switch (xo5) {
                case 18: res = (float)(ctx->f[rA].d / ctx->f[rB].d); break;
                case 20: res = (float)(ctx->f[rA].d - ctx->f[rB].d); break;
                case 21: res = (float)(ctx->f[rA].d + ctx->f[rB].d); break;
                case 22: res = (float)std::sqrt(ctx->f[rB].d); break;
                case 24: res = (float)(1.0 / ctx->f[rB].d); break;
                case 25: res = (float)(ctx->f[rA].d * ctx->f[fC].d); break;
                case 28: res = (float)(ctx->f[rA].d * ctx->f[fC].d - ctx->f[rB].d); break;
                case 29: res = (float)(ctx->f[rA].d * ctx->f[fC].d + ctx->f[rB].d); break;
                case 30: res = (float)(-(ctx->f[rA].d * ctx->f[fC].d - ctx->f[rB].d)); break;
                case 31: res = (float)(-(ctx->f[rA].d * ctx->f[fC].d + ctx->f[rB].d)); break;
                default: break;
            }
            SyncSingleFP(ctx->f[rD], (double)res);
            if (rc) UpdateCR1(ctx);
            break;
        }
        case 63: { // double fp ops
            uint32_t fC = (instr >> 6) & 0x1F;
            uint32_t xo5 = (instr >> 1) & 0x1F;
            auto SyncD = [&](double val) {
                ctx->f[rD].d = val;
                ctx->f[rD].ps[0] = (float)val;
                if (rc) UpdateCR1(ctx);
            };
            if (xo10 == 0 || xo10 == 32) { // fcmpu / fcmpo
                PPC_CompareFP(ctx, (instr >> 23) & 7u, ctx->f[rA].d, ctx->f[rB].d);
            } else if (xo10 == 64) { // mcrfs
                PPC_Mcrfs(ctx, (instr >> 23) & 7u, (instr >> 18) & 7u);
            } else if (xo10 == 134) { // mtfsfi
                PPC_Mtfsfi(ctx, (instr >> 23) & 7u, (instr >> 12) & 0xFu);
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 12) { // frsp
                SyncSingleFP(ctx->f[rD], (double)(float)ctx->f[rB].d);
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 14 || xo10 == 15) { // fctiw / fctiwz
                PPC_Fctiw(ctx, rD, ctx->f[rB].d, xo10 == 15);
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 38) { // mtfsb1
                ctx->fpscr |= (1u << (31 - rD));
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 70) { // mtfsb0
                ctx->fpscr &= ~(1u << (31 - rD));
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 40) { // fneg
                SyncD(-ctx->f[rB].d);
            } else if (xo10 == 72) { // fmr
                ctx->f[rD] = ctx->f[rB];
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 136) { // fnabs
                SyncD(-std::fabs(ctx->f[rB].d));
            } else if (xo10 == 264) { // fabs
                SyncD(std::fabs(ctx->f[rB].d));
            } else if (xo10 == 583) { // mffs
                ctx->f[rD].u64 = ctx->fpscr;
                if (rc) UpdateCR1(ctx);
            } else if (xo10 == 711) { // mtfsf
                PPC_Mtfsf(ctx, (instr >> 17) & 0xFFu, (uint32_t)ctx->f[rB].u64);
                if (rc) UpdateCR1(ctx);
            } else {
                switch (xo5) {
                    case 18: SyncD(ctx->f[rA].d / ctx->f[rB].d); break;
                    case 20: SyncD(ctx->f[rA].d - ctx->f[rB].d); break;
                    case 21: SyncD(ctx->f[rA].d + ctx->f[rB].d); break;
                    case 22: SyncD(std::sqrt(ctx->f[rB].d)); break;
                    case 23: SyncD((ctx->f[rA].d >= 0.0) ? ctx->f[fC].d : ctx->f[rB].d); break;
                    case 24: SyncD(1.0 / ctx->f[rB].d); break;
                    case 25: SyncD(ctx->f[rA].d * ctx->f[fC].d); break;
                    case 26: SyncD(1.0 / std::sqrt(ctx->f[rB].d)); break;
                    case 28: SyncD(ctx->f[rA].d * ctx->f[fC].d - ctx->f[rB].d); break;
                    case 29: SyncD(ctx->f[rA].d * ctx->f[fC].d + ctx->f[rB].d); break;
                    case 30: SyncD(-(ctx->f[rA].d * ctx->f[fC].d - ctx->f[rB].d)); break;
                    case 31: SyncD(-(ctx->f[rA].d * ctx->f[fC].d + ctx->f[rB].d)); break;
                    default: {
                        static uint32_t s_unh4 = 0;
                        if (s_unh4++ < 16) Log("[UNHANDLED-OP4] pc=" + HexStr(ctx->pc) + " instr=" + HexStr(instr) + " xo5=" + std::to_string(xo5));
                        break;
                    }
                }
            }
            break;
        }
        default: {
            static uint32_t s_unhMain = 0;
            if (s_unhMain++ < 16) Log("[UNHANDLED-OP] pc=" + HexStr(ctx->pc) + " instr=" + HexStr(instr) + " op=" + std::to_string(op) + " xo10=" + std::to_string(xo10));
            break;
        }
    }

    ctx->pc = next_pc;
    return true;
}

} // namespace WiiPort
