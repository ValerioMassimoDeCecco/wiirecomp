#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <windows.h>
#include "wii_types.hpp"
#include "ppc_bitops.hpp"

namespace WiiPort {

struct JitChainState {
    uint64_t steps;
    uint32_t exitKind;
    int32_t  callDepth;
};
static_assert(offsetof(JitChainState, steps) == 0, "JitChainState::steps");
static_assert(offsetof(JitChainState, exitKind) == 8, "JitChainState::exitKind");
static_assert(offsetof(JitChainState, callDepth) == 12, "JitChainState::callDepth");

using JitBlockFn = uint32_t (*)(PPCContext* ctx, uint8_t* mem1, uint8_t* mem2, JitChainState* state);
using WgPipeFn   = void (*)(void* opaque, uint32_t sizeBytes, uint32_t val);

class PPCJitX64 {
public:
    enum ExitKind : uint8_t {
        EXIT_NORMAL = 0,
        EXIT_BRANCH = 1,
        EXIT_CALL   = 2,
        EXIT_RETURN = 3,
        EXIT_BAIL   = 4,
    };

    static constexpr uint32_t kMaxBlockInstrs = 64;
    static constexpr uint32_t kMaxBlockSteps  = 2048;
    static constexpr size_t   kSlabSize       = 16u * 1024u * 1024u;
    static constexpr size_t   kMaxBlockBytes  = 16u * 1024u;
    static constexpr uint32_t kNumSets        = 16384u; // 16384 * 4 = 65536 entries (1 MB)
    static constexpr uint32_t kWays           = 4u;
    static constexpr uint32_t kMem1Pages      = 0x01800000u >> 12; // 6144
    static constexpr uint32_t kMem2Pages      = 0x03400000u >> 12; // 13312
    static constexpr uint32_t kTotalPages     = kMem1Pages + kMem2Pages;

    PPCJitX64() = default;
    PPCJitX64(const PPCJitX64&) = delete;
    PPCJitX64& operator=(const PPCJitX64&) = delete;

    ~PPCJitX64() {
        if (codeSlab) {
            VirtualFree(codeSlab, 0, MEM_RELEASE);
            codeSlab = nullptr;
        }
        std::free(cache);
        std::free(pageBlockCount);
        std::free(pageLineMask);
        cache = nullptr;
        pageBlockCount = nullptr;
        pageLineMask = nullptr;
    }

    void SetWgPipeHandler(void* opaque, WgPipeFn fn) {
        wgPipeOpaque = opaque;
        wgPipeFn = fn;
        Reset();
    }

    void Reset() {
        codeUsed = 0;
        if (cache) std::memset(cache, 0, sizeof(JitEntry) * kNumSets * kWays);
        if (pageBlockCount) std::memset(pageBlockCount, 0, sizeof(uint16_t) * kTotalPages);
        if (pageLineMask) std::memset(pageLineMask, 0, sizeof(uint64_t) * kTotalPages);
        evictCursor = 0;
    }

    WII_NOINLINE void InvalidateRange(uint32_t ea) {
        if (!cache || !pageBlockCount || !pageLineMask) return;
        uint32_t norm = NormalizeGuestAddr(ea);
        if (norm == 0) return;
        uint32_t pageIdx = AddrToPageIdx(norm);
        if (pageIdx >= kTotalPages || pageBlockCount[pageIdx] == 0) return;
        if ((pageLineMask[pageIdx] & (1ULL << ((norm >> 6) & 63u))) == 0ULL) return;
        ++g_Prof.jitInvals;

        uint32_t lineStart = norm & ~31u;
        uint32_t regionBase = (norm >= 0x90000000u) ? 0x90000000u : 0x80000000u;
        uint32_t maxSpan = (kMaxBlockInstrs - 1u) * 4u;
        uint32_t minPc = ((lineStart - regionBase) > maxSpan) ? (lineStart - maxSpan) : regionBase;
        for (uint32_t candPc = minPc; candPc <= lineStart + 28u; candPc += 4u) {
            if (JitEntry* e = Lookup(candPc)) {
                if (e->endPc > lineStart) {
                    ClearEntry(*e);
                }
            }
        }
    }

    WII_FORCEINLINE void InvalidateMem1OffsetFast(uint32_t offset) {
        uint32_t p = offset >> 12;
        if (pageLineMask && (pageLineMask[p] & (1ULL << ((offset >> 6) & 63u))) != 0ULL) {
            InvalidateRange(0x80000000u + offset);
        }
    }

    WII_FORCEINLINE void InvalidateMem2OffsetFast(uint32_t offset) {
        uint32_t p = kMem1Pages + (offset >> 12);
        if (pageLineMask && (pageLineMask[p] & (1ULL << ((offset >> 6) & 63u))) != 0ULL) {
            InvalidateRange(0x90000000u + offset);
        }
    }

    WII_FORCEINLINE void InvalidateMem1Offset(uint32_t offset) {
        uint32_t p = offset >> 12;
        if (pageLineMask && p < kMem1Pages && (pageLineMask[p] & (1ULL << ((offset >> 6) & 63u))) != 0ULL) {
            InvalidateRange(0x80000000u + offset);
        }
    }

    WII_FORCEINLINE void InvalidateMem2Offset(uint32_t offset) {
        uint32_t p = kMem1Pages + (offset >> 12);
        if (pageLineMask && p < kTotalPages && (pageLineMask[p] & (1ULL << ((offset >> 6) & 63u))) != 0ULL) {
            InvalidateRange(0x90000000u + offset);
        }
    }

    bool RunOrCompile(PPCContext* ctx,
                      uint8_t* mem1,
                      uint8_t* mem2,
                      void (* const * dispatchTable)(PPCContext*),
                      uint32_t dispatchCount,
                      uint64_t& outSteps,
                      uint8_t& outExitKind,
                      int32_t* ioCallDepth = nullptr) {
        uint32_t pc = ctx->pc;
        if (!IsJitEligible(pc, dispatchTable, dispatchCount)) return false;

        JitEntry* entry = Lookup(pc);
        if (!entry) {
            ++g_Prof.jitCompiles;
            entry = CompileBlock(pc, mem1, mem2, dispatchTable, dispatchCount);
        }
        if (!entry || entry->fn == NoJitSentinel()) return false;

        JitChainState state{ 0ULL, EXIT_NORMAL, ioCallDepth ? *ioCallDepth : 0 };
        uint32_t nextPc = entry->fn(ctx, mem1, mem2, &state);
        ctx->pc = nextPc;
        outSteps = state.steps;
        outExitKind = static_cast<uint8_t>(state.exitKind);
        if (ioCallDepth) *ioCallDepth = state.callDepth;
        return state.steps > 0;
    }

    static bool IsJitEligible(uint32_t pc, void (* const * dispatchTable)(PPCContext*), uint32_t dispatchCount) {
        if ((pc & 3u) != 0u) return false;
        if (pc >= 0x80000100u && (pc - 0x80000000u) < 0x01800000u) {
            uint32_t idx = (pc - 0x80000000u) >> 2;
            return dispatchTable && idx < dispatchCount && dispatchTable[idx] == nullptr;
        }
        return (pc - 0x90000000u) < 0x03400000u;
    }

private:
    struct JitEntry {
        uint32_t   pc;
        uint32_t   endPc;
        JitBlockFn fn;
        uintptr_t  body;
        uintptr_t  pad;
    };
    static_assert(sizeof(JitEntry) == 32, "JitEntry must be 32 bytes for JIT chaining");
    static_assert(offsetof(JitEntry, pc) == 0, "JitEntry::pc");
    static_assert(offsetof(JitEntry, body) == 16, "JitEntry::body");

    enum Reg : uint8_t {
        RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7,
        R8  = 8, R9  = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15
    };

    enum TargetSrc : uint8_t { TARGET_IMM = 0, TARGET_LR = 1, TARGET_CTR = 2 };

    struct ExitStub {
        size_t    jumpOff;
        uint32_t  targetPc;
        uint32_t  addSteps;
        uint32_t  linkPc;
        uint8_t   exitKind;
        TargetSrc targetSrc;
    };

    struct ForwardPatch {
        size_t   jumpOff;
        uint32_t targetIdx;
    };

    struct Emitter {
        uint8_t* buf = nullptr;
        size_t   pos = 0;
        size_t   cap = 0;
        bool     overflow = false;

        void Emit8(uint8_t b) {
            if (pos + 1 > cap) { overflow = true; return; }
            buf[pos++] = b;
        }
        void Emit32(uint32_t v) {
            if (pos + 4 > cap) { overflow = true; return; }
            std::memcpy(buf + pos, &v, 4);
            pos += 4;
        }
        void Emit64(uint64_t v) {
            if (pos + 8 > cap) { overflow = true; return; }
            std::memcpy(buf + pos, &v, 8);
            pos += 8;
        }
        void PatchRel32(size_t off, size_t target) {
            if (off + 4 > cap) return;
            int32_t rel = static_cast<int32_t>(static_cast<intptr_t>(target) - static_cast<intptr_t>(off + 4));
            std::memcpy(buf + off, &rel, 4);
        }

        void EmitRex(bool w, uint8_t reg, uint8_t idx, uint8_t rm) {
            uint8_t r = 0x40u | (w ? 8u : 0u) | ((reg >> 3) << 2) | ((idx >> 3) << 1) | (rm >> 3);
            if (r != 0x40u) Emit8(r);
        }
        void EmitModRM_Reg(uint8_t reg, uint8_t rm) {
            Emit8(0xC0u | ((reg & 7u) << 3) | (rm & 7u));
        }
        void EmitModRM_Mem(uint8_t reg, Reg base, int32_t disp) {
            // Note: callers never pass RSP/R12 as base.
            if (disp == 0 && (base & 7u) != 5u) {
                Emit8(((reg & 7u) << 3) | (base & 7u));
            } else if (disp >= -128 && disp <= 127) {
                Emit8(0x40u | ((reg & 7u) << 3) | (base & 7u));
                Emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
            } else {
                Emit8(0x80u | ((reg & 7u) << 3) | (base & 7u));
                Emit32(static_cast<uint32_t>(disp));
            }
        }

        void Push(Reg r) { if (r >= 8) Emit8(0x41); Emit8(0x50u + (r & 7u)); }
        void Pop(Reg r)  { if (r >= 8) Emit8(0x41); Emit8(0x58u + (r & 7u)); }
        void Ret()       { Emit8(0xC3); }
        void AddSubRsp32(bool isAdd, uint8_t imm) { EmitRex(true, 0, 0, RSP); Emit8(0x83); EmitModRM_Reg(isAdd ? 0 : 5, RSP); Emit8(imm); }
        void CallReg(Reg r) { if (r >= 8) Emit8(0x41); Emit8(0xFF); EmitModRM_Reg(2, r); }
        void JmpReg(Reg r)  { if (r >= 8) Emit8(0x41); Emit8(0xFF); EmitModRM_Reg(4, r); }

        void Mov64RR(Reg dst, Reg src) { EmitRex(true, src, 0, dst); Emit8(0x89); EmitModRM_Reg(src, dst); }
        void Mov32RR(Reg dst, Reg src) { EmitRex(false, src, 0, dst); Emit8(0x89); EmitModRM_Reg(src, dst); }
        void Mov32RI(Reg dst, uint32_t imm) { EmitRex(false, 0, 0, dst); Emit8(0xB8u + (dst & 7u)); Emit32(imm); }
        void Mov64RI(Reg dst, uint64_t imm) { EmitRex(true, 0, 0, dst); Emit8(0xB8u + (dst & 7u)); Emit64(imm); }

        void Mov32RM(Reg dst, Reg base, int32_t disp) { EmitRex(false, dst, 0, base); Emit8(0x8B); EmitModRM_Mem(dst, base, disp); }
        void Mov64RM(Reg dst, Reg base, int32_t disp) { EmitRex(true, dst, 0, base); Emit8(0x8B); EmitModRM_Mem(dst, base, disp); }
        void Mov32MR(Reg base, int32_t disp, Reg src) { EmitRex(false, src, 0, base); Emit8(0x89); EmitModRM_Mem(src, base, disp); }
        void Mov64MR(Reg base, int32_t disp, Reg src) { EmitRex(true, src, 0, base); Emit8(0x89); EmitModRM_Mem(src, base, disp); }
        void Mov32MI(Reg base, int32_t disp, uint32_t imm) { EmitRex(false, 0, 0, base); Emit8(0xC7); EmitModRM_Mem(0, base, disp); Emit32(imm); }
        void Add32MI(Reg base, int32_t disp, int8_t imm)   { EmitRex(false, 0, 0, base); Emit8(0x83); EmitModRM_Mem(0, base, disp); Emit8(static_cast<uint8_t>(imm)); }
        void Cmp32MI(Reg base, int32_t disp, int8_t imm)   { EmitRex(false, 0, 0, base); Emit8(0x83); EmitModRM_Mem(7, base, disp); Emit8(static_cast<uint8_t>(imm)); }
        void Cmp16MI(Reg base, int32_t disp, int8_t imm) { Emit8(0x66); EmitRex(false, 0, 0, base); Emit8(0x83); EmitModRM_Mem(7, base, disp); Emit8(static_cast<uint8_t>(imm)); }

        void Add64RR(Reg dst, Reg src) { EmitRex(true, src, 0, dst); Emit8(0x01); EmitModRM_Reg(src, dst); }
        void Alu64RR(uint8_t op, Reg dst, Reg src) { EmitRex(true, src, 0, dst); Emit8(op); EmitModRM_Reg(src, dst); }
        void Alu32RR(uint8_t op, Reg dst, Reg src) { EmitRex(false, src, 0, dst); Emit8(op); EmitModRM_Reg(src, dst); }
        void Alu32RM(uint8_t op, Reg dst, Reg base, int32_t disp) { EmitRex(false, dst, 0, base); Emit8(op); EmitModRM_Mem(dst, base, disp); }
        void Alu32RI(uint8_t ext, Reg dst, uint32_t imm) {
            int32_t simm = static_cast<int32_t>(imm);
            if (simm >= -128 && simm <= 127) {
                EmitRex(false, 0, 0, dst); Emit8(0x83); EmitModRM_Reg(ext, dst); Emit8(static_cast<uint8_t>(static_cast<int8_t>(simm)));
            } else {
                EmitRex(false, 0, 0, dst); Emit8(0x81); EmitModRM_Reg(ext, dst); Emit32(imm);
            }
        }
        void Test64RR(Reg a, Reg b) { EmitRex(true, b, 0, a); Emit8(0x85); EmitModRM_Reg(b, a); }
        void Test32RR(Reg a, Reg b) { EmitRex(false, b, 0, a); Emit8(0x85); EmitModRM_Reg(b, a); }
        void Test32RI(Reg dst, uint32_t imm) { EmitRex(false, 0, 0, dst); Emit8(0xF7); EmitModRM_Reg(0, dst); Emit32(imm); }
        void Test32MI(Reg base, int32_t disp, uint32_t imm) { EmitRex(false, 0, 0, base); Emit8(0xF7); EmitModRM_Mem(0, base, disp); Emit32(imm); }

        void Not32(Reg dst) { EmitRex(false, 0, 0, dst); Emit8(0xF7); EmitModRM_Reg(2, dst); }
        void Neg32(Reg dst) { EmitRex(false, 0, 0, dst); Emit8(0xF7); EmitModRM_Reg(3, dst); }
        void Dec32(Reg dst) { EmitRex(false, 0, 0, dst); Emit8(0xFF); EmitModRM_Reg(1, dst); }
        void Cdq()          { Emit8(0x99); }
        void Bswap32(Reg r) { if (r >= 8) Emit8(0x41); Emit8(0x0F); Emit8(0xC8u + (r & 7u)); }
        void Bswap64(Reg r) { EmitRex(true, 0, 0, r); Emit8(0x0F); Emit8(0xC8u + (r & 7u)); }
        void Ror64RI(Reg dst, uint8_t sh) { EmitRex(true, 0, 0, dst); Emit8(0xC1); EmitModRM_Reg(1, dst); Emit8(sh & 63u); }

        void SseMem(uint8_t prefix, uint8_t op, uint8_t xmm, Reg base, int32_t disp) {
            if (prefix) Emit8(prefix);
            EmitRex(false, xmm, 0, base);
            Emit8(0x0F); Emit8(op); EmitModRM_Mem(xmm, base, disp);
        }
        void SseRR(uint8_t prefix, uint8_t op, uint8_t xmmDst, uint8_t xmmSrc) {
            if (prefix) Emit8(prefix);
            EmitRex(false, xmmDst, 0, xmmSrc);
            Emit8(0x0F); Emit8(op); EmitModRM_Reg(xmmDst, xmmSrc);
        }
        void MovssRM(uint8_t xmm, Reg base, int32_t disp)  { SseMem(0xF3, 0x10, xmm, base, disp); }
        void MovssMR(Reg base, int32_t disp, uint8_t xmm)  { SseMem(0xF3, 0x11, xmm, base, disp); }
        void MovsdRM(uint8_t xmm, Reg base, int32_t disp)  { SseMem(0xF2, 0x10, xmm, base, disp); }
        void MovsdMR(Reg base, int32_t disp, uint8_t xmm)  { SseMem(0xF2, 0x11, xmm, base, disp); }
        void MovqXmmRM(uint8_t xmm, Reg base, int32_t disp){ SseMem(0xF3, 0x7E, xmm, base, disp); }
        void MovlpsMR(Reg base, int32_t disp, uint8_t xmm) { SseMem(0x00, 0x13, xmm, base, disp); }
        void MovupsRM(uint8_t xmm, Reg base, int32_t disp) { SseMem(0x00, 0x10, xmm, base, disp); }
        void MovupsMR(Reg base, int32_t disp, uint8_t xmm) { SseMem(0x00, 0x11, xmm, base, disp); }
        void Movd32ToXmm(uint8_t xmm, Reg gpr)   { Emit8(0x66); EmitRex(false, xmm, 0, gpr); Emit8(0x0F); Emit8(0x6E); EmitModRM_Reg(xmm, gpr); }
        void Movd32FromXmm(Reg gpr, uint8_t xmm) { Emit8(0x66); EmitRex(false, xmm, 0, gpr); Emit8(0x0F); Emit8(0x7E); EmitModRM_Reg(xmm, gpr); }
        void Movq64ToXmm(uint8_t xmm, Reg gpr)   { Emit8(0x66); EmitRex(true,  xmm, 0, gpr); Emit8(0x0F); Emit8(0x6E); EmitModRM_Reg(xmm, gpr); }

        void Imul32RM(Reg dst, Reg base, int32_t disp) { EmitRex(false, dst, 0, base); Emit8(0x0F); Emit8(0xAF); EmitModRM_Mem(dst, base, disp); }
        void Imul32RMI(Reg dst, Reg base, int32_t disp, int32_t imm) {
            if (imm >= -128 && imm <= 127) {
                EmitRex(false, dst, 0, base); Emit8(0x6B); EmitModRM_Mem(dst, base, disp); Emit8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
            } else {
                EmitRex(false, dst, 0, base); Emit8(0x69); EmitModRM_Mem(dst, base, disp); Emit32(static_cast<uint32_t>(imm));
            }
        }

        void Imul32RRI(Reg dst, Reg src, uint32_t imm) { EmitRex(false, dst, 0, src); Emit8(0x69); EmitModRM_Reg(dst, src); Emit32(imm); }
        void Shift64RI(uint8_t ext, Reg dst, uint8_t sh) {
            if (sh == 0) return;
            EmitRex(true, 0, 0, dst); Emit8(0xC1); EmitModRM_Reg(ext, dst); Emit8(sh & 63u);
        }
        void Shift32RI(uint8_t ext, Reg dst, uint8_t sh) {
            if (sh == 0) return;
            EmitRex(false, 0, 0, dst); Emit8(0xC1); EmitModRM_Reg(ext, dst); Emit8(sh & 31u);
        }
        void Shift64CL(uint8_t ext, Reg dst) { EmitRex(true, 0, 0, dst); Emit8(0xD3); EmitModRM_Reg(ext, dst); }
        void Shift32CL(uint8_t ext, Reg dst) { EmitRex(false, 0, 0, dst); Emit8(0xD3); EmitModRM_Reg(ext, dst); }

        void CmovCC32(uint8_t cc, Reg dst, Reg src) { EmitRex(false, dst, 0, src); Emit8(0x0F); Emit8(cc); EmitModRM_Reg(dst, src); }
        void SetCC_CL(uint8_t cc) { Emit8(0x0F); Emit8(cc); Emit8(0xC1); }
        void Movzx32R8_CL(Reg dst) { EmitRex(false, dst, 0, RCX); Emit8(0x0F); Emit8(0xB6); EmitModRM_Reg(dst, RCX); }

        size_t JmpRel32()            { Emit8(0xE9); size_t o = pos; Emit32(0); return o; }
        size_t JccRel32(uint8_t cc)  { Emit8(0x0F); Emit8(0x80u + cc); size_t o = pos; Emit32(0); return o; }
    };

    static constexpr uint8_t CC_B = 0x2, CC_AE = 0x3, CC_Z = 0x4, CC_NZ = 0x5, CC_L = 0xC, CC_LE = 0xE, CC_G = 0xF;

    static constexpr int32_t OffR(uint32_t r)    { return static_cast<int32_t>(offsetof(PPCContext, r) + (r & 31u) * sizeof(uint32_t)); }
    static constexpr int32_t OffF_D(uint32_t f)  { return static_cast<int32_t>(offsetof(PPCContext, f) + (f & 31u) * sizeof(PairedSingle) + offsetof(PairedSingle, d)); }
    static constexpr int32_t OffF_PS(uint32_t f) { return static_cast<int32_t>(offsetof(PPCContext, f) + (f & 31u) * sizeof(PairedSingle) + offsetof(PairedSingle, ps)); }
    static constexpr int32_t OffF_PS1(uint32_t f){ return OffF_PS(f) + static_cast<int32_t>(sizeof(float)); }
    static constexpr int32_t OffCR()             { return static_cast<int32_t>(offsetof(PPCContext, cr)); }
    static constexpr int32_t OffLR()             { return static_cast<int32_t>(offsetof(PPCContext, lr)); }
    static constexpr int32_t OffCTR()            { return static_cast<int32_t>(offsetof(PPCContext, ctr)); }
    static constexpr int32_t OffXER()            { return static_cast<int32_t>(offsetof(PPCContext, xer)); }
    static constexpr int32_t OffFPSCR()          { return static_cast<int32_t>(offsetof(PPCContext, fpscr)); }
    static constexpr int32_t OffGQR(uint32_t i)  { return static_cast<int32_t>(offsetof(PPCContext, gqr) + (i & 7u) * sizeof(GQRRegister)); }
    static_assert(offsetof(GQRRegister, l_type) == offsetof(GQRRegister, l_scale) + 1, "GQR load layout");
    static_assert(offsetof(GQRRegister, s_type) == offsetof(GQRRegister, s_scale) + 1, "GQR store layout");

    static JitBlockFn NoJitSentinel() { return reinterpret_cast<JitBlockFn>(uintptr_t(1)); }

    static uint32_t NormalizeGuestAddr(uint32_t ea) {
        uint8_t top1 = static_cast<uint8_t>((ea >> 24) & 0xF8u);
        if (top1 == 0x00u || top1 == 0x80u || top1 == 0xC0u || top1 == 0xE0u) {
            uint32_t phys = ea & 0x07FFFFFFu;
            return (phys < 0x01800000u) ? (0x80000000u + phys) : 0u;
        }
        uint8_t top2 = static_cast<uint8_t>((ea >> 24) & 0xFCu);
        if (top2 == 0x90u || top2 == 0xD0u || top2 == 0x10u) {
            uint32_t off = ea & 0x03FFFFFFu;
            return (off < 0x03400000u) ? (0x90000000u + off) : 0u;
        }
        return 0u;
    }

    static uint32_t AddrToPageIdx(uint32_t normPc) {
        if ((normPc - 0x80000000u) < 0x01800000u) return (normPc - 0x80000000u) >> 12;
        if ((normPc - 0x90000000u) < 0x03400000u) return kMem1Pages + ((normPc - 0x90000000u) >> 12);
        return kTotalPages;
    }

    static uint32_t FetchInstr(uint32_t pc, const uint8_t* mem1, const uint8_t* mem2) {
        if ((pc - 0x80000000u) < 0x01800000u) {
            return WII_BYTESWAP32(*reinterpret_cast<const uint32_t*>(mem1 + (pc - 0x80000000u)));
        }
        return WII_BYTESWAP32(*reinterpret_cast<const uint32_t*>(mem2 + (pc - 0x90000000u)));
    }

    static uint32_t SetIndex(uint32_t pc) {
        return (((pc >> 2) * 2654435761u) >> 18) & (kNumSets - 1u);
    }

    JitEntry* Lookup(uint32_t pc) {
        if (!cache) return nullptr;
        uint32_t base = SetIndex(pc) * kWays;
        for (uint32_t w = 0; w < kWays; ++w) {
            if (cache[base + w].pc == pc) return &cache[base + w];
        }
        return nullptr;
    }

    void AdjustPageCounts(uint32_t pc, uint32_t endPc, int32_t delta) {
        if (pc == 0 || endPc <= pc) return;
        uint32_t p0 = AddrToPageIdx(pc);
        uint32_t p1 = AddrToPageIdx(endPc - 1u);
        for (uint32_t p = p0; p <= p1 && p < kTotalPages; ++p) {
            int32_t v = static_cast<int32_t>(pageBlockCount[p]) + delta;
            if (v > 0) {
                pageBlockCount[p] = static_cast<uint16_t>(v);
            } else {
                pageBlockCount[p] = 0u;
                if (pageLineMask) pageLineMask[p] = 0ULL;
            }
        }
    }

    void ClearEntry(JitEntry& e) {
        if (e.fn != NoJitSentinel()) {
            AdjustPageCounts(e.pc, e.endPc, -1);
        }
        e.pc = 0;
        e.endPc = 0;
        e.fn = nullptr;
        e.body = 0;
        e.pad = 0;
    }

    void MarkInsertedEntry(uint32_t pc, uint32_t endPc, JitBlockFn fn) {
        if (fn == NoJitSentinel()) return;
        AdjustPageCounts(pc, endPc, +1);
        for (uint32_t addr = pc & ~63u; addr < endPc; addr += 64u) {
            uint32_t p = AddrToPageIdx(addr);
            if (p < kTotalPages) pageLineMask[p] |= (1ULL << ((addr >> 6) & 63u));
        }
    }

    JitEntry* Insert(uint32_t pc, uint32_t endPc, JitBlockFn fn, uintptr_t body = 0) {
        uint32_t base = SetIndex(pc) * kWays;
        for (uint32_t w = 0; w < kWays; ++w) {
            if (cache[base + w].pc == 0 || cache[base + w].pc == pc) {
                if (cache[base + w].pc != 0) ClearEntry(cache[base + w]);
                cache[base + w] = { pc, endPc, fn, body, 0 };
                MarkInsertedEntry(pc, endPc, fn);
                return &cache[base + w];
            }
        }
        uint32_t victim = (evictCursor++) & (kWays - 1u);
        ClearEntry(cache[base + victim]);
        cache[base + victim] = { pc, endPc, fn, body, 0 };
        MarkInsertedEntry(pc, endPc, fn);
        return &cache[base + victim];
    }

    static bool IsSupportedInstr(uint32_t instr) {
        if (instr == 0u) return false;
        uint32_t op   = (instr >> 26) & 0x3Fu;
        uint32_t xo10 = (instr >> 1) & 0x3FFu;
        bool     rc   = (instr & 1u) != 0u;
        switch (op) {
            case 7: case 8: case 10: case 11: case 12: case 13: case 14: case 15:
            case 16: case 18:
            case 20: case 21: case 23: case 24: case 25: case 26: case 27: case 28: case 29:
            case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39:
            case 40: case 41: case 42: case 43: case 44: case 45:
            case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55:
            case 56: case 57: case 60: case 61:
                return true;
            case 4: {
                uint32_t xo6 = (instr >> 1) & 0x3Fu;
                uint32_t xo5 = (instr >> 1) & 0x1Fu;
                if (xo6 == 6 || xo6 == 38 || xo6 == 7 || xo6 == 39) return true;
                if (rc) return false;
                if (xo10 == 40 || xo10 == 72 || xo10 == 136 || xo10 == 264 ||
                    xo10 == 528 || xo10 == 560 || xo10 == 592 || xo10 == 624) return true;
                switch (xo5) {
                    case 10: case 11: case 12: case 13: case 14: case 15:
                    case 18: case 20: case 21: case 25: case 28: case 29: case 30: case 31:
                        return true;
                    default: return false;
                }
            }
            case 59: {
                if (rc) return false;
                uint32_t xo5 = (instr >> 1) & 0x1Fu;
                switch (xo5) {
                    case 18: case 20: case 21: case 25: case 28: case 29: case 30: case 31:
                        return true;
                    default: return false;
                }
            }
            case 63: {
                if (xo10 == 0 || xo10 == 32) return true;
                if (rc) return false;
                if (xo10 == 12 || xo10 == 15 || xo10 == 40 || xo10 == 72 || xo10 == 136 || xo10 == 264) return true;
                uint32_t xo5 = (instr >> 1) & 0x1Fu;
                switch (xo5) {
                    case 18: case 20: case 21: case 23: case 25: case 28: case 29: case 30: case 31:
                        return true;
                    default: return false;
                }
            }
            case 19:
                if (xo10 == 16) return !rc; // blr / bclr
                if (xo10 == 528) return ((instr >> 21) & 4u) != 0u; // bctr / bctrl
                return false;
            case 31:
                switch (xo10) {
                    case 0: case 32: case 266: case 40: case 104: case 28: case 444:
                    case 316: case 124: case 60: case 24: case 536: case 824:
                    case 954: case 922: case 235: case 26: case 75: case 11: case 491: case 459:
                    case 23: case 55: case 151: case 183: case 87: case 119:
                    case 215: case 247: case 279: case 311: case 343: case 375:
                    case 407: case 439:
                    case 535: case 567: case 599: case 631:
                    case 663: case 695: case 727: case 759:
                        return true;
                    case 339: case 467: {
                        uint32_t rA = (instr >> 16) & 0x1Fu;
                        uint32_t rB = (instr >> 11) & 0x1Fu;
                        uint32_t spr = (rB << 5) | rA;
                        return spr == 1u || spr == 8u || spr == 9u;
                    }
                    default: return false;
                }
            default: return false;
        }
    }

    static bool IsTerminalBranch(uint32_t instr) {
        uint32_t op   = (instr >> 26) & 0x3Fu;
        uint32_t xo10 = (instr >> 1) & 0x3FFu;
        uint32_t bo   = (instr >> 21) & 0x1Fu;
        if (op == 18) {
            if ((instr & 1u) == 0u) return true; // b / ba
            // bl $+4 (AA=0, li=4) is get-PC idiom; continue block across it
            int32_t li = static_cast<int32_t>(instr & 0x03FFFFFCu);
            if (li & 0x02000000) li |= static_cast<int32_t>(0xFC000000u);
            return !((instr & 2u) == 0u && li == 4);
        }
        if (op == 16 && (bo & 0x14u) == 0x14u) {
            if ((instr & 1u) == 0u) return true;
            int32_t bd = static_cast<int32_t>(instr & 0xFFFCu);
            if (bd & 0x8000) bd |= static_cast<int32_t>(0xFFFF0000u);
            return !((instr & 2u) == 0u && bd == 4);
        }
        if (op == 19 && (xo10 == 16 || xo10 == 528) && (bo & 0x14u) == 0x14u) return true;
        return false;
    }

    // Updates CR0 from RAX; clobbers RAX, RCX, RDX, R8.
    static void EmitUpdateCR0(Emitter& e) {
        e.Test32RR(RAX, RAX);
        e.Mov32RI(RCX, 2);
        e.Mov32RI(RDX, 8);
        e.Mov32RI(R8, 4);
        e.CmovCC32(0x48, RCX, RDX); // cmovs
        e.CmovCC32(0x4F, RCX, R8);  // cmovg
        e.Mov32RM(RDX, RBX, OffXER());
        e.Shift32RI(5, RDX, 31);    // shr edx, 31
        e.Alu32RR(0x09, RCX, RDX);  // or ecx, edx
        e.Shift32RI(4, RCX, 28);    // shl ecx, 28
        e.Mov32RM(RAX, RBX, OffCR());
        e.Alu32RI(4, RAX, 0x0FFFFFFFu);
        e.Alu32RR(0x09, RAX, RCX);
        e.Mov32MR(RBX, OffCR(), RAX);
    }

    // Compares EAX (val1) vs EDX (val2); clobbers RAX, RCX, RDX, R8, R9.
    static void EmitUpdateCRField(Emitter& e, uint32_t crfD, bool logical) {
        e.Alu32RR(0x39, RAX, RDX); // cmp eax, edx
        e.Mov32RI(RCX, 2);
        e.Mov32RI(R8, 8);
        e.Mov32RI(R9, 4);
        e.CmovCC32(logical ? 0x42u : 0x4Cu, RCX, R8); // cmovb / cmovl
        e.CmovCC32(logical ? 0x47u : 0x4Fu, RCX, R9); // cmova / cmovg
        e.Mov32RM(RDX, RBX, OffXER());
        e.Shift32RI(5, RDX, 31);
        e.Alu32RR(0x09, RCX, RDX);
        uint32_t shift = 28u - (crfD & 7u) * 4u;
        e.Shift32RI(4, RCX, static_cast<uint8_t>(shift));
        e.Mov32RM(RAX, RBX, OffCR());
        e.Alu32RI(4, RAX, ~(0xFu << shift));
        e.Alu32RR(0x09, RAX, RCX);
        e.Mov32MR(RBX, OffCR(), RAX);
    }

    // Updates XER[CA] from current CPU flag via setcc cl. Clobbers ECX, EDX.
    static void EmitSetXERCarryFromFlag(Emitter& e, uint8_t setccOp) {
        e.SetCC_CL(setccOp);
        e.Movzx32R8_CL(RCX);
        e.Shift32RI(4, RCX, 29);
        e.Mov32RM(RDX, RBX, OffXER());
        e.Alu32RI(4, RDX, 0xDFFFFFFFu);
        e.Alu32RR(0x09, RDX, RCX);
        e.Mov32MR(RBX, OffXER(), RDX);
    }

    static void EmitCondFailJumps(Emitter& e, uint32_t bo, uint32_t bi, std::vector<size_t>& failPatches) {
        if ((bo & 4u) == 0u) {
            e.Mov32RM(RAX, RBX, OffCTR());
            e.Dec32(RAX);
            e.Mov32MR(RBX, OffCTR(), RAX);
            failPatches.push_back(e.JccRel32((bo & 2u) ? CC_NZ : CC_Z));
        }
        if ((bo & 16u) == 0u) {
            e.Test32MI(RBX, OffCR(), 1u << (31u - (bi & 31u)));
            failPatches.push_back(e.JccRel32((bo & 8u) ? CC_Z : CC_NZ));
        }
    }

    static void EmitResolveRamAddr(Emitter& e,
                                   std::vector<ExitStub>& exits,
                                   uint32_t curPc,
                                   uint32_t stepsOnBail,
                                   uint32_t rA,
                                   uint32_t rB,
                                   int32_t simm,
                                   bool isIndexed,
                                   bool isUpdate,
                                   uint8_t sizeBytes,
                                   bool isStore,
                                   size_t* outNonRamPatch = nullptr) {
        // Compute EA in EAX without mutating guest registers yet.
        if (isIndexed) {
            if (rA == 0 && !isUpdate) {
                e.Mov32RM(RAX, RBX, OffR(rB));
            } else {
                e.Mov32RM(RAX, RBX, OffR(rA));
                e.Alu32RM(0x03, RAX, RBX, OffR(rB)); // add eax, [rbx + rB]
            }
        } else {
            if (rA == 0 && !isUpdate) {
                e.Mov32RI(RAX, static_cast<uint32_t>(simm));
            } else {
                e.Mov32RM(RAX, RBX, OffR(rA));
                if (simm != 0) e.Alu32RI(0, RAX, static_cast<uint32_t>(simm));
            }
        }

        // Bail out to Step() on 0x800000E4 (idle-fiber bootstrap) before modifying anything.
        if (isStore && sizeBytes == 4) {
            e.Alu32RI(7, RAX, 0x800000E4u); // cmp eax, 0x800000E4
            exits.push_back({ e.JccRel32(CC_Z), curPc, stepsOnBail, 0, EXIT_BAIL, TARGET_IMM });
        }

        // Fast MEM1/MEM2 check; host address into RDX while keeping EA in EAX.
        e.Mov32RR(RDX, RAX);
        e.Alu32RI(5, RDX, 0x80000000u); // sub edx, 0x80000000
        e.Alu32RI(7, RDX, 0x01800000u - (sizeBytes - 1u));
        size_t jMem1 = e.JccRel32(CC_B);

        e.Mov32RR(RDX, RAX);
        e.Alu32RI(5, RDX, 0x90000000u); // sub edx, 0x90000000
        e.Alu32RI(7, RDX, 0x03400000u - (sizeBytes - 1u));
        size_t jOut = e.JccRel32(CC_AE);
        if (outNonRamPatch) *outNonRamPatch = jOut;
        else exits.push_back({ jOut, curPc, stepsOnBail, 0, EXIT_BAIL, TARGET_IMM });
        e.Add64RR(RDX, RDI); // mem2 + off
        size_t jDoneAddr = e.JmpRel32();

        e.PatchRel32(jMem1, e.pos);
        e.Add64RR(RDX, RSI); // mem1 + off
        e.PatchRel32(jDoneAddr, e.pos);
    }

    void EmitWgPipeGuard(Emitter& e,
                         std::vector<ExitStub>& exits,
                         size_t nonRamPatch,
                         uint32_t curPc,
                         uint32_t stepsOnBail,
                         uint8_t sizeBytes) const {
        e.PatchRel32(nonRamPatch, e.pos);
        e.Mov32RR(RDX, RAX);
        e.Alu32RI(5, RDX, 0xCC008000u);
        e.Alu32RI(7, RDX, (sizeBytes == 8u) ? 124u : 128u);
        exits.push_back({ e.JccRel32(CC_AE), curPc, stepsOnBail, 0, EXIT_BAIL, TARGET_IMM });
    }

    void EmitWgPipeCall(Emitter& e, uint32_t sizeBytes) const {
        e.Mov64RI(RCX, reinterpret_cast<uintptr_t>(wgPipeOpaque));
        e.Mov32RI(RDX, sizeBytes);
        e.Mov64RI(RAX, reinterpret_cast<uintptr_t>(wgPipeFn));
        e.CallReg(RAX);
    }

    void EmitMemOp(Emitter& e,
                   std::vector<ExitStub>& exits,
                   uint32_t curPc,
                   uint32_t stepsOnBail,
                   uint32_t rD,
                   uint32_t rA,
                   uint32_t rB,
                   int32_t simm,
                   bool isIndexed,
                   uint8_t sizeBytes,
                   bool isStore,
                   bool isSigned,
                   bool isUpdate) const {
        size_t nonRamPatch = 0;
        bool useWgPipe = isStore && wgPipeFn != nullptr;
        EmitResolveRamAddr(e, exits, curPc, stepsOnBail, rA, rB, simm, isIndexed, isUpdate, sizeBytes, isStore,
                           useWgPipe ? &nonRamPatch : nullptr);

        if (isStore) {
            e.Mov32RM(RCX, RBX, OffR(rD));
            if (sizeBytes == 4) {
                e.Bswap32(RCX);
                e.Mov32MR(RDX, 0, RCX);
            } else if (sizeBytes == 2) {
                e.Emit8(0x66); e.Emit8(0xC1); e.Emit8(0xC1); e.Emit8(0x08); // rol cx, 8
                e.Emit8(0x66); e.Emit8(0x89); e.Emit8(0x0A);                // mov [rdx], cx
            } else {
                e.Emit8(0x88); e.Emit8(0x0A); // mov [rdx], cl
            }
            if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
            if (useWgPipe) {
                size_t jDone = e.JmpRel32();
                EmitWgPipeGuard(e, exits, nonRamPatch, curPc, stepsOnBail, sizeBytes);
                e.Mov32RM(R8, RBX, OffR(rD));
                if (sizeBytes < 4) e.Alu32RI(4, R8, (sizeBytes == 1) ? 0xFFu : 0xFFFFu);
                if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
                EmitWgPipeCall(e, sizeBytes);
                e.PatchRel32(jDone, e.pos);
            }
        } else {
            if (sizeBytes == 4) {
                e.Mov32RM(RCX, RDX, 0);
                e.Bswap32(RCX);
            } else if (sizeBytes == 2) {
                e.Emit8(0x0F); e.Emit8(0xB7); e.Emit8(0x0A);                // movzx ecx, word [rdx]
                e.Emit8(0x66); e.Emit8(0xC1); e.Emit8(0xC1); e.Emit8(0x08); // rol cx, 8
                if (isSigned) {
                    e.Emit8(0x0F); e.Emit8(0xBF); e.Emit8(0xC9);            // movsx ecx, cx
                }
            } else {
                e.Emit8(0x0F); e.Emit8(0xB6); e.Emit8(0x0A);                // movzx ecx, byte [rdx]
            }
            e.Mov32MR(RBX, OffR(rD), RCX);
            if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
        }
    }

    static void EmitStoreSingleSync(Emitter& e, uint32_t rD) {
        e.SseRR(0xF2, 0x5A, 0, 0);        // cvtsd2ss xmm0, xmm0
        e.SseRR(0xF3, 0x5A, 1, 0);        // cvtss2sd xmm1, xmm0
        e.MovsdMR(RBX, OffF_D(rD), 1);
        e.SseRR(0x00, 0x14, 0, 0);        // unpcklps xmm0, xmm0
        e.MovlpsMR(RBX, OffF_PS(rD), 0);
    }

    static void EmitStoreDoubleSync(Emitter& e, uint32_t rD) {
        e.MovsdMR(RBX, OffF_D(rD), 0);
        e.SseRR(0xF2, 0x5A, 0, 0);        // cvtsd2ss xmm0, xmm0
        e.MovssMR(RBX, OffF_PS(rD), 0);
    }

    static void EmitStorePS(Emitter& e, uint32_t rD, uint8_t xmmSrc = 0) {
        e.MovlpsMR(RBX, OffF_PS(rD), xmmSrc);
        e.SseRR(0xF3, 0x5A, 1, xmmSrc);   // cvtss2sd xmm1, xmmSrc
        e.MovsdMR(RBX, OffF_D(rD), 1);
    }

    void EmitFpMemOp(Emitter& e,
                     std::vector<ExitStub>& exits,
                     uint32_t curPc,
                     uint32_t stepsOnBail,
                     uint32_t rD,
                     uint32_t rA,
                     uint32_t rB,
                     int32_t simm,
                     bool isIndexed,
                     bool isUpdate,
                     bool isDouble,
                     bool isStore) const {
        uint8_t sizeBytes = isDouble ? 8u : 4u;
        size_t nonRamPatch = 0;
        bool useWgPipe = isStore && wgPipeFn != nullptr;
        EmitResolveRamAddr(e, exits, curPc, stepsOnBail, rA, rB, simm, isIndexed, isUpdate, sizeBytes, isStore,
                           useWgPipe ? &nonRamPatch : nullptr);
        if (isStore) {
            if (isDouble) {
                e.Mov64RM(RCX, RBX, OffF_D(rD));
                e.Bswap64(RCX);
                e.Mov64MR(RDX, 0, RCX);
            } else {
                e.MovsdRM(0, RBX, OffF_D(rD));
                e.SseRR(0xF2, 0x5A, 0, 0);
                e.Movd32FromXmm(RCX, 0);
                e.Bswap32(RCX);
                e.Mov32MR(RDX, 0, RCX);
            }
            if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
            if (useWgPipe) {
                size_t jDone = e.JmpRel32();
                EmitWgPipeGuard(e, exits, nonRamPatch, curPc, stepsOnBail, sizeBytes);
                if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
                if (isDouble) {
                    e.Mov32RM(R8, RBX, OffF_D(rD) + 4);
                    EmitWgPipeCall(e, 4u);
                    e.Mov32RM(R8, RBX, OffF_D(rD));
                    EmitWgPipeCall(e, 4u);
                } else {
                    e.MovsdRM(0, RBX, OffF_D(rD));
                    e.SseRR(0xF2, 0x5A, 0, 0);
                    e.Movd32FromXmm(R8, 0);
                    EmitWgPipeCall(e, 4u);
                }
                e.PatchRel32(jDone, e.pos);
            }
        } else {
            if (isDouble) {
                e.Mov64RM(RCX, RDX, 0);
                e.Bswap64(RCX);
                e.Mov64MR(RBX, OffF_D(rD), RCX);
                e.Movq64ToXmm(0, RCX);
                e.SseRR(0xF2, 0x5A, 0, 0);
                e.SseRR(0x00, 0x14, 0, 0);
                e.MovlpsMR(RBX, OffF_PS(rD), 0);
            } else {
                e.Mov32RM(RCX, RDX, 0);
                e.Bswap32(RCX);
                e.Movd32ToXmm(0, RCX);
                e.SseRR(0xF3, 0x5A, 0, 0);
                EmitStoreSingleSync(e, rD);
            }
            if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
        }
    }

    void EmitPsqMemOp(Emitter& e,
                      std::vector<ExitStub>& exits,
                      uint32_t curPc,
                      uint32_t stepsOnBail,
                      uint32_t instr,
                      uint32_t rD,
                      uint32_t rA,
                      uint32_t rB,
                      bool isIndexed,
                      bool isUpdate,
                      bool isStore) const {
        bool w = (((instr >> (isIndexed ? 10u : 15u)) & 1u) != 0u);
        uint32_t iGqr = (instr >> (isIndexed ? 7u : 12u)) & 7u;
        int32_t d = 0;
        if (!isIndexed) {
            d = static_cast<int32_t>(instr & 0xFFFu);
            if (d & 0x800) d |= static_cast<int32_t>(0xFFFFF000u);
        }
        int32_t gqrOff = OffGQR(iGqr) + static_cast<int32_t>(
            isStore ? offsetof(GQRRegister, s_scale) : offsetof(GQRRegister, l_scale));
        e.Cmp16MI(RBX, gqrOff, 0);
        exits.push_back({ e.JccRel32(CC_NZ), curPc, stepsOnBail, 0, EXIT_BAIL, TARGET_IMM });

        uint8_t sizeBytes = w ? 4u : 8u;
        size_t nonRamPatch = 0;
        bool useWgPipe = isStore && wgPipeFn != nullptr;
        EmitResolveRamAddr(e, exits, curPc, stepsOnBail, rA, rB, d, isIndexed, isUpdate, sizeBytes, isStore,
                           useWgPipe ? &nonRamPatch : nullptr);
        if (isStore) {
            if (w) {
                e.Mov32RM(RCX, RBX, OffF_PS(rD));
                e.Bswap32(RCX);
                e.Mov32MR(RDX, 0, RCX);
            } else {
                e.Mov64RM(RCX, RBX, OffF_PS(rD));
                e.Ror64RI(RCX, 32);
                e.Bswap64(RCX);
                e.Mov64MR(RDX, 0, RCX);
            }
            if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
            if (useWgPipe) {
                size_t jDone = e.JmpRel32();
                EmitWgPipeGuard(e, exits, nonRamPatch, curPc, stepsOnBail, sizeBytes);
                if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
                e.Mov32RM(R8, RBX, OffF_PS(rD));
                EmitWgPipeCall(e, 4u);
                if (!w) {
                    e.Mov32RM(R8, RBX, OffF_PS1(rD));
                    EmitWgPipeCall(e, 4u);
                }
                e.PatchRel32(jDone, e.pos);
            }
        } else {
            if (w) {
                e.Mov32RM(RCX, RDX, 0);
                e.Bswap32(RCX);
                e.Mov32MR(RBX, OffF_PS(rD), RCX);
                e.Mov32MI(RBX, OffF_PS1(rD), 0x3F800000u);
            } else {
                e.Mov64RM(RCX, RDX, 0);
                e.Bswap64(RCX);
                e.Ror64RI(RCX, 32);
                e.Mov64MR(RBX, OffF_PS(rD), RCX);
            }
            e.Movd32ToXmm(0, RCX);
            e.SseRR(0xF3, 0x5A, 0, 0);
            e.MovsdMR(RBX, OffF_D(rD), 0);
            if (isUpdate) e.Mov32MR(RBX, OffR(rA), RAX);
        }
    }

    static void EmitFpArithSD(Emitter& e, uint32_t xo5, uint32_t rA, uint32_t rB, uint32_t fC) {
        e.MovsdRM(0, RBX, OffF_D(rA));
        if (xo5 == 18 || xo5 == 20 || xo5 == 21) {
            e.MovsdRM(1, RBX, OffF_D(rB));
            e.SseRR(0xF2, (xo5 == 18) ? 0x5Eu : ((xo5 == 20) ? 0x5Cu : 0x58u), 0, 1);
            return;
        }
        e.MovsdRM(2, RBX, OffF_D(fC));
        e.SseRR(0xF2, 0x59, 0, 2);
        if (xo5 >= 28) {
            e.MovsdRM(1, RBX, OffF_D(rB));
            e.SseRR(0xF2, (xo5 == 28 || xo5 == 30) ? 0x5Cu : 0x58u, 0, 1);
            if (xo5 >= 30) {
                e.Mov64RI(RCX, 0x8000000000000000ULL);
                e.Movq64ToXmm(2, RCX);
                e.SseRR(0x00, 0x57, 0, 2);
            }
        }
    }

    static void EmitOp63(Emitter& e, uint32_t instr, uint32_t rD, uint32_t rA, uint32_t rB, uint32_t xo10) {
        uint32_t fC = (instr >> 6) & 0x1Fu;
        uint32_t xo5 = (instr >> 1) & 0x1Fu;
        if (xo10 == 0 || xo10 == 32) { // fcmpu / fcmpo
            e.MovsdRM(0, RBX, OffF_D(rA));
            e.MovsdRM(1, RBX, OffF_D(rB));
            e.SseRR(0x66, 0x2E, 0, 1);
            e.Mov32RI(RCX, 2);
            e.Mov32RI(RDX, 8);
            e.Mov32RI(R8,  4);
            e.Mov32RI(R9,  1);
            e.CmovCC32(0x42, RCX, RDX); // cmovb
            e.CmovCC32(0x47, RCX, R8);  // cmova
            e.CmovCC32(0x4A, RCX, R9);  // cmovp
            e.Mov32RM(RAX, RBX, OffFPSCR());
            e.Alu32RI(4, RAX, 0xFFFF0FFFu);
            e.Mov32RR(RDX, RCX);
            e.Shift32RI(4, RDX, 12);
            e.Alu32RR(0x09, RAX, RDX);
            e.Mov32MR(RBX, OffFPSCR(), RAX);
            uint32_t shift = 28u - ((instr >> 23) & 7u) * 4u;
            e.Shift32RI(4, RCX, static_cast<uint8_t>(shift));
            e.Mov32RM(RAX, RBX, OffCR());
            e.Alu32RI(4, RAX, ~(0xFu << shift));
            e.Alu32RR(0x09, RAX, RCX);
            e.Mov32MR(RBX, OffCR(), RAX);
        } else if (xo10 == 12) { // frsp
            e.MovsdRM(0, RBX, OffF_D(rB));
            EmitStoreSingleSync(e, rD);
        } else if (xo10 == 15) { // fctiwz
            e.MovsdRM(0, RBX, OffF_D(rB));
            e.SseRR(0xF2, 0x2C, RAX, 0);          // cvttsd2si eax, xmm0
            e.Alu32RI(7, RAX, 0x80000000u);       // cmp eax, INT32_MIN
            size_t jOk = e.JccRel32(CC_NZ);
            e.SseRR(0x66, 0x57, 1, 1);            // xorpd xmm1, xmm1 (0.0)
            e.SseRR(0x66, 0x2E, 0, 1);            // ucomisd xmm0, xmm1
            size_t jNotPos = e.JccRel32(0x6u);    // jbe not_pos (negative or NaN -> keep INT32_MIN)
            e.Mov32RI(RAX, 0x7FFFFFFFu);          // overflow positive -> INT32_MAX
            e.PatchRel32(jNotPos, e.pos);
            e.PatchRel32(jOk, e.pos);
            e.Mov64RI(RCX, 0xFFF8000000000000ULL);
            e.Alu64RR(0x09, RCX, RAX);            // or rcx, rax (eax zero-extended)
            e.Mov64MR(RBX, OffF_D(rD), RCX);
        } else if (xo10 == 72) { // fmr
            e.MovupsRM(0, RBX, OffF_D(rB));
            e.MovupsMR(RBX, OffF_D(rD), 0);
        } else if (xo10 == 40 || xo10 == 136 || xo10 == 264) { // fneg / fnabs / fabs
            e.MovsdRM(0, RBX, OffF_D(rB));
            e.Mov64RI(RCX, (xo10 == 264) ? 0x7FFFFFFFFFFFFFFFULL : 0x8000000000000000ULL);
            e.Movq64ToXmm(2, RCX);
            e.SseRR(0x00, (xo10 == 264) ? 0x54u : ((xo10 == 136) ? 0x56u : 0x57u), 0, 2);
            EmitStoreDoubleSync(e, rD);
        } else if (xo5 == 23) { // fsel: (fA >= 0.0) ? fC : fB (NaN -> fB)
            e.MovsdRM(0, RBX, OffF_D(rA));
            e.SseRR(0x00, 0x57, 1, 1);
            e.SseRR(0x66, 0x2E, 0, 1);
            e.MovsdRM(0, RBX, OffF_D(fC));
            size_t jNan = e.JccRel32(0xAu);
            size_t jOk  = e.JccRel32(CC_AE);
            e.PatchRel32(jNan, e.pos);
            e.MovsdRM(0, RBX, OffF_D(rB));
            e.PatchRel32(jOk, e.pos);
            EmitStoreDoubleSync(e, rD);
        } else {
            EmitFpArithSD(e, xo5, rA, rB, fC);
            EmitStoreDoubleSync(e, rD);
        }
    }

    void EmitOp4(Emitter& e,
                 std::vector<ExitStub>& exits,
                 uint32_t curPc,
                 uint32_t stepsOnBail,
                 uint32_t instr,
                 uint32_t rD,
                 uint32_t rA,
                 uint32_t rB,
                 uint32_t xo10) const {
        uint32_t xo6 = (instr >> 1) & 0x3Fu;
        if (xo6 == 6 || xo6 == 38 || xo6 == 7 || xo6 == 39) {
            EmitPsqMemOp(e, exits, curPc, stepsOnBail, instr, rD, rA, rB, true, xo6 >= 32u, (xo6 & 1u) != 0u);
            return;
        }
        uint32_t fC = (instr >> 6) & 0x1Fu;
        uint32_t xo5 = (instr >> 1) & 0x1Fu;
        if (xo10 == 72) {
            e.MovqXmmRM(0, RBX, OffF_PS(rB));
            EmitStorePS(e, rD);
        } else if (xo10 == 40 || xo10 == 136 || xo10 == 264) {
            e.MovqXmmRM(0, RBX, OffF_PS(rB));
            e.Mov64RI(RCX, (xo10 == 264) ? 0x7FFFFFFF7FFFFFFFULL : 0x8000000080000000ULL);
            e.Movq64ToXmm(2, RCX);
            e.SseRR(0x00, (xo10 == 264) ? 0x54u : ((xo10 == 136) ? 0x56u : 0x57u), 0, 2);
            EmitStorePS(e, rD);
        } else if (xo10 == 528 || xo10 == 560 || xo10 == 592 || xo10 == 624) {
            e.MovqXmmRM(0, RBX, OffF_PS(rA));
            e.MovqXmmRM(1, RBX, OffF_PS(rB));
            e.SseRR(0x00, 0x14, 0, 1);
            if (xo10 != 528) {
                e.SseRR(0x00, 0xC6, 0, 0);
                e.Emit8((xo10 == 560) ? 0x0Cu : ((xo10 == 592) ? 0x06u : 0x0Eu));
            }
            EmitStorePS(e, rD);
        } else if (xo5 == 10 || xo5 == 11) {
            e.MovqXmmRM(0, RBX, OffF_PS(rA));
            e.MovqXmmRM(1, RBX, OffF_PS(rB));
            e.MovqXmmRM(2, RBX, OffF_PS(fC));
            e.SseRR(0x00, 0xC6, 1, 1); e.Emit8(0x01);
            e.SseRR(0xF3, 0x58, 0, 1);
            if (xo5 == 10) {
                e.SseRR(0x00, 0x14, 0, 2);
                e.SseRR(0x00, 0xC6, 0, 0); e.Emit8(0x0C);
                EmitStorePS(e, rD, 0);
            } else {
                e.SseRR(0x00, 0x14, 2, 0);
                EmitStorePS(e, rD, 2);
            }
        } else {
            e.MovqXmmRM(0, RBX, OffF_PS(rA));
            if (xo5 == 18 || xo5 == 20 || xo5 == 21) {
                e.MovqXmmRM(1, RBX, OffF_PS(rB));
                e.SseRR(0x00, (xo5 == 18) ? 0x5Eu : ((xo5 == 20) ? 0x5Cu : 0x58u), 0, 1);
            } else {
                e.MovqXmmRM(2, RBX, OffF_PS(fC));
                if (xo5 == 12 || xo5 == 14) { e.SseRR(0x00, 0xC6, 2, 2); e.Emit8(0x00); }
                if (xo5 == 13 || xo5 == 15) { e.SseRR(0x00, 0xC6, 2, 2); e.Emit8(0x55); }
                e.SseRR(0x00, 0x59, 0, 2);
                if (xo5 == 14 || xo5 == 15 || xo5 >= 28) {
                    e.MovqXmmRM(1, RBX, OffF_PS(rB));
                    e.SseRR(0x00, (xo5 == 28 || xo5 == 30) ? 0x5Cu : 0x58u, 0, 1);
                    if (xo5 >= 30) {
                        e.Mov64RI(RCX, 0x8000000080000000ULL);
                        e.Movq64ToXmm(2, RCX);
                        e.SseRR(0x00, 0x57, 0, 2);
                    }
                }
            }
            EmitStorePS(e, rD);
        }
    }

    JitEntry* CompileBlock(uint32_t startPc,
                           const uint8_t* mem1,
                           const uint8_t* mem2,
                           void (* const * dispatchTable)(PPCContext*),
                           uint32_t dispatchCount) {
        if (!codeSlab) {
            codeSlab = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSlabSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!codeSlab) return nullptr;
        }
        if (!cache) {
            cache = static_cast<JitEntry*>(std::calloc(kNumSets * kWays, sizeof(JitEntry)));
            if (!cache) return nullptr;
        }
        if (!pageBlockCount) {
            pageBlockCount = static_cast<uint16_t*>(std::calloc(kTotalPages, sizeof(uint16_t)));
            if (!pageBlockCount) return nullptr;
        }
        if (!pageLineMask) {
            pageLineMask = static_cast<uint64_t*>(std::calloc(kTotalPages, sizeof(uint64_t)));
            if (!pageLineMask) return nullptr;
        }
        if (codeUsed + kMaxBlockBytes > kSlabSize) {
            Reset();
        }

        // Pass 1: collect contiguous supported block and mark intra-block branch targets.
        uint32_t instrs[kMaxBlockInstrs];
        bool     isTarget[kMaxBlockInstrs] = {};
        uint32_t count = 0;

        while (count < kMaxBlockInstrs) {
            uint32_t curPc = startPc + count * 4u;
            if (!IsJitEligible(curPc, dispatchTable, dispatchCount)) break;
            uint32_t instr = FetchInstr(curPc, mem1, mem2);
            if (!IsSupportedInstr(instr)) break;
            instrs[count++] = instr;
            if (IsTerminalBranch(instr)) break;
        }

        if (count == 0) {
            return Insert(startPc, startPc + 4u, NoJitSentinel());
        }

        uint32_t blockEndPc = startPc + count * 4u;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t instr = instrs[i];
            uint32_t op = (instr >> 26) & 0x3Fu;
            if ((op == 18 || op == 16) && (instr & 1u) == 0u) {
                uint32_t curPc = startPc + i * 4u;
                uint32_t target = 0;
                if (op == 18) {
                    int32_t li = static_cast<int32_t>(instr & 0x03FFFFFCu);
                    if (li & 0x02000000) li |= static_cast<int32_t>(0xFC000000u);
                    target = (instr & 2u) ? static_cast<uint32_t>(li) : (curPc + static_cast<uint32_t>(li));
                } else {
                    int32_t bd = static_cast<int32_t>(instr & 0xFFFCu);
                    if (bd & 0x8000) bd |= static_cast<int32_t>(0xFFFF0000u);
                    target = (instr & 2u) ? static_cast<uint32_t>(bd) : (curPc + static_cast<uint32_t>(bd));
                }
                if (target >= startPc && target < blockEndPc) {
                    isTarget[(target - startPc) >> 2] = true;
                }
            }
        }

        // Pass 2: emit x86-64 machine code.
        Emitter e{ codeSlab + codeUsed, 0, kSlabSize - codeUsed, false };
        e.Push(RBX);
        e.Push(RSI);
        e.Push(RDI);
        e.Push(R12);
        e.Push(R13);
        e.AddSubRsp32(false, 32);
        e.Mov64RR(RBX, RCX); // ctx
        e.Mov64RR(RSI, RDX); // mem1
        e.Mov64RR(RDI, R8);  // mem2
        e.Mov64RR(R13, R9);  // &JitChainState
        e.Alu32RR(0x31, R12, R12); // xor r12d, r12d (stepsExecuted = 0)
        const uintptr_t bodyPtr = reinterpret_cast<uintptr_t>(codeSlab + codeUsed + e.pos);

        size_t instrOff[kMaxBlockInstrs] = {};
        std::vector<ForwardPatch> fwdPatches;
        std::vector<ExitStub> exits;
        uint32_t segStartIdx = 0;
        bool endsWithUncondJump = false;

        for (uint32_t i = 0; i < count; ++i) {
            uint32_t curPc = startPc + i * 4u;
            if (isTarget[i]) {
                if (i > segStartIdx) {
                    e.Alu32RI(0, R12, i - segStartIdx);
                }
                segStartIdx = i;
                instrOff[i] = e.pos;
                for (const auto& fp : fwdPatches) {
                    if (fp.targetIdx == i) e.PatchRel32(fp.jumpOff, e.pos);
                }
            } else {
                instrOff[i] = e.pos;
            }

            uint32_t instr = instrs[i];
            uint32_t op   = (instr >> 26) & 0x3Fu;
            uint32_t rD   = (instr >> 21) & 0x1Fu;
            uint32_t rA   = (instr >> 16) & 0x1Fu;
            uint32_t rB   = (instr >> 11) & 0x1Fu;
            int32_t  simm = static_cast<int32_t>(static_cast<int16_t>(instr & 0xFFFFu));
            uint32_t uimm = instr & 0xFFFFu;
            uint32_t xo10 = (instr >> 1) & 0x3FFu;
            bool     rc   = (instr & 1u) != 0u;
            uint32_t stepsOnBail  = i - segStartIdx;
            uint32_t stepsOnTaken = stepsOnBail + 1u;

            switch (op) {
                case 14: // addi / li
                    if (rA == 0) {
                        e.Mov32MI(RBX, OffR(rD), static_cast<uint32_t>(simm));
                    } else {
                        e.Mov32RM(RAX, RBX, OffR(rA));
                        if (simm != 0) e.Alu32RI(0, RAX, static_cast<uint32_t>(simm));
                        e.Mov32MR(RBX, OffR(rD), RAX);
                    }
                    break;
                case 15: // addis / lis
                    if (rA == 0) {
                        e.Mov32MI(RBX, OffR(rD), uimm << 16);
                    } else {
                        e.Mov32RM(RAX, RBX, OffR(rA));
                        if (uimm != 0) e.Alu32RI(0, RAX, uimm << 16);
                        e.Mov32MR(RBX, OffR(rD), RAX);
                    }
                    break;
                case 24: // ori
                    if (!(rD == 0 && rA == 0 && uimm == 0)) {
                        e.Mov32RM(RAX, RBX, OffR(rD));
                        if (uimm != 0) e.Alu32RI(1, RAX, uimm);
                        e.Mov32MR(RBX, OffR(rA), RAX);
                    }
                    break;
                case 25: // oris
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    if (uimm != 0) e.Alu32RI(1, RAX, uimm << 16);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    break;
                case 26: // xori
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    if (uimm != 0) e.Alu32RI(6, RAX, uimm);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    break;
                case 27: // xoris
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    if (uimm != 0) e.Alu32RI(6, RAX, uimm << 16);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    break;
                case 28: // andi.
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    e.Alu32RI(4, RAX, uimm);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    EmitUpdateCR0(e);
                    break;
                case 29: // andis.
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    e.Alu32RI(4, RAX, uimm << 16);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    EmitUpdateCR0(e);
                    break;
                case 10: // cmpli
                    e.Mov32RM(RAX, RBX, OffR(rA));
                    e.Mov32RI(RDX, uimm);
                    EmitUpdateCRField(e, (instr >> 23) & 7u, true);
                    break;
                case 11: // cmpi
                    e.Mov32RM(RAX, RBX, OffR(rA));
                    e.Mov32RI(RDX, static_cast<uint32_t>(simm));
                    EmitUpdateCRField(e, (instr >> 23) & 7u, false);
                    break;
                case 7: // mulli
                    e.Imul32RMI(RAX, RBX, OffR(rA), simm);
                    e.Mov32MR(RBX, OffR(rD), RAX);
                    break;
                case 8: // subfic
                    e.Mov32RI(RAX, static_cast<uint32_t>(simm));
                    e.Alu32RM(0x2B, RAX, RBX, OffR(rA)); // sub eax, [rbx + rA]
                    e.Mov32MR(RBX, OffR(rD), RAX);
                    EmitSetXERCarryFromFlag(e, 0x93u);   // setnc (no borrow = CA)
                    break;
                case 12: // addic
                case 13: // addic.
                    e.Mov32RM(RAX, RBX, OffR(rA));
                    e.Alu32RI(0, RAX, static_cast<uint32_t>(simm));
                    e.Mov32MR(RBX, OffR(rD), RAX);
                    EmitSetXERCarryFromFlag(e, 0x92u);   // setc
                    if (op == 13) EmitUpdateCR0(e);
                    break;
                case 21: { // rlwinm
                    uint32_t sh = (instr >> 11) & 0x1Fu;
                    uint32_t mask = GeneratePPCMask((instr >> 6) & 0x1Fu, (instr >> 1) & 0x1Fu);
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    e.Shift32RI(0, RAX, static_cast<uint8_t>(sh)); // rol
                    if (mask != 0xFFFFFFFFu) e.Alu32RI(4, RAX, mask);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    if (rc) EmitUpdateCR0(e);
                    break;
                }
                case 20: { // rlwimi
                    uint32_t sh = (instr >> 11) & 0x1Fu;
                    uint32_t mask = GeneratePPCMask((instr >> 6) & 0x1Fu, (instr >> 1) & 0x1Fu);
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    e.Shift32RI(0, RAX, static_cast<uint8_t>(sh));
                    e.Alu32RI(4, RAX, mask);
                    e.Mov32RM(RDX, RBX, OffR(rA));
                    e.Alu32RI(4, RDX, ~mask);
                    e.Alu32RR(0x09, RAX, RDX);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    if (rc) EmitUpdateCR0(e);
                    break;
                }
                case 23: { // rlwnm
                    uint32_t mask = GeneratePPCMask((instr >> 6) & 0x1Fu, (instr >> 1) & 0x1Fu);
                    e.Mov32RM(RAX, RBX, OffR(rD));
                    e.Mov32RM(RCX, RBX, OffR(rB));
                    e.Shift32CL(0, RAX);
                    if (mask != 0xFFFFFFFFu) e.Alu32RI(4, RAX, mask);
                    e.Mov32MR(RBX, OffR(rA), RAX);
                    if (rc) EmitUpdateCR0(e);
                    break;
                }
                case 32: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 4, false, false, false); break; // lwz
                case 33: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 4, false, false, true);  break; // lwzu
                case 34: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 1, false, false, false); break; // lbz
                case 35: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 1, false, false, true);  break; // lbzu
                case 36: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 4, true,  false, false); break; // stw
                case 37: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 4, true,  false, true);  break; // stwu
                case 38: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 1, true,  false, false); break; // stb
                case 39: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 1, true,  false, true);  break; // stbu
                case 40: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 2, false, false, false); break; // lhz
                case 41: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 2, false, false, true);  break; // lhzu
                case 42: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 2, false, true,  false); break; // lha
                case 43: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 2, false, true,  true);  break; // lhau
                case 44: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 2, true,  false, false); break; // sth
                case 45: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, 2, true,  false, true);  break; // sthu
                case 48: case 49: case 50: case 51:
                case 52: case 53: case 54: case 55:
                    EmitFpMemOp(e, exits, curPc, stepsOnBail, rD, rA, 0, simm, false, (op & 1u) != 0u, (op & 2u) != 0u, op >= 52u);
                    break;
                case 56: case 57: case 60: case 61:
                    EmitPsqMemOp(e, exits, curPc, stepsOnBail, instr, rD, rA, 0, false, (op & 1u) != 0u, op >= 60u);
                    break;
                case 4:
                    EmitOp4(e, exits, curPc, stepsOnBail, instr, rD, rA, rB, xo10);
                    break;
                case 59:
                    EmitFpArithSD(e, (instr >> 1) & 0x1Fu, rA, rB, (instr >> 6) & 0x1Fu);
                    EmitStoreSingleSync(e, rD);
                    break;
                case 63:
                    EmitOp63(e, instr, rD, rA, rB, xo10);
                    break;
                case 18: { // b, bl, ba, bla
                    int32_t li = static_cast<int32_t>(instr & 0x03FFFFFCu);
                    if (li & 0x02000000) li |= static_cast<int32_t>(0xFC000000u);
                    uint32_t target = (instr & 2u) ? static_cast<uint32_t>(li) : (curPc + static_cast<uint32_t>(li));
                    if (rc) {
                        e.Mov32MI(RBX, OffLR(), curPc + 4u);
                        if (target != curPc + 4u) {
                            exits.push_back({ e.JmpRel32(), target, stepsOnTaken, 0, EXIT_CALL, TARGET_IMM });
                            endsWithUncondJump = true;
                        }
                    } else if (target >= startPc && target < blockEndPc) {
                        uint32_t tIdx = (target - startPc) >> 2;
                        e.Alu32RI(0, R12, stepsOnTaken);
                        e.Alu32RI(7, R12, kMaxBlockSteps);
                        exits.push_back({ e.JccRel32(CC_AE), target, 0, 0, EXIT_BAIL, TARGET_IMM });
                        size_t j = e.JmpRel32();
                        if (tIdx <= i) e.PatchRel32(j, instrOff[tIdx]);
                        else fwdPatches.push_back({ j, tIdx });
                        endsWithUncondJump = true;
                    } else {
                        exits.push_back({ e.JmpRel32(), target, stepsOnTaken, 0, EXIT_BRANCH, TARGET_IMM });
                        endsWithUncondJump = true;
                    }
                    break;
                }
                case 16: { // bc, bca, bcl, bcla
                    int32_t bd = static_cast<int32_t>(instr & 0xFFFCu);
                    if (bd & 0x8000) bd |= static_cast<int32_t>(0xFFFF0000u);
                    uint32_t target = (instr & 2u) ? static_cast<uint32_t>(bd) : (curPc + static_cast<uint32_t>(bd));
                    uint32_t bo = (instr >> 21) & 0x1Fu;
                    uint32_t bi = (instr >> 16) & 0x1Fu;
                    std::vector<size_t> failPatches;
                    if (rc) e.Mov32MI(RBX, OffLR(), curPc + 4u);
                    EmitCondFailJumps(e, bo, bi, failPatches);
                    if (rc) {
                        if (target != curPc + 4u) {
                            exits.push_back({ e.JmpRel32(), target, stepsOnTaken, 0, EXIT_CALL, TARGET_IMM });
                            if ((bo & 0x14u) == 0x14u) endsWithUncondJump = true;
                        }
                    } else if (target >= startPc && target < blockEndPc) {
                        uint32_t tIdx = (target - startPc) >> 2;
                        e.Alu32RI(0, R12, stepsOnTaken);
                        e.Alu32RI(7, R12, kMaxBlockSteps);
                        exits.push_back({ e.JccRel32(CC_AE), target, 0, 0, EXIT_BAIL, TARGET_IMM });
                        size_t j = e.JmpRel32();
                        if (tIdx <= i) e.PatchRel32(j, instrOff[tIdx]);
                        else fwdPatches.push_back({ j, tIdx });
                        if ((bo & 0x14u) == 0x14u) endsWithUncondJump = true;
                    } else {
                        exits.push_back({ e.JmpRel32(), target, stepsOnTaken, 0, EXIT_BRANCH, TARGET_IMM });
                        if ((bo & 0x14u) == 0x14u) endsWithUncondJump = true;
                    }
                    for (size_t off : failPatches) e.PatchRel32(off, e.pos);
                    break;
                }
                case 19: {
                    uint32_t bo = (instr >> 21) & 0x1Fu;
                    uint32_t bi = (instr >> 16) & 0x1Fu;
                    std::vector<size_t> failPatches;
                    if (rc && xo10 != 16) e.Mov32MI(RBX, OffLR(), curPc + 4u);
                    EmitCondFailJumps(e, bo, bi, failPatches);
                    if (xo10 == 16) {
                        exits.push_back({ e.JmpRel32(), 0, stepsOnTaken, 0, EXIT_RETURN, TARGET_LR });
                    } else {
                        exits.push_back({ e.JmpRel32(), 0, stepsOnTaken, 0,
                                          rc ? EXIT_CALL : EXIT_BRANCH, TARGET_CTR });
                    }
                    if ((bo & 0x14u) == 0x14u) endsWithUncondJump = true;
                    for (size_t off : failPatches) e.PatchRel32(off, e.pos);
                    break;
                }
                case 31: {
                    switch (xo10) {
                        case 0: // cmp
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Mov32RM(RDX, RBX, OffR(rB));
                            EmitUpdateCRField(e, (instr >> 23) & 7u, false);
                            break;
                        case 32: // cmpl
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Mov32RM(RDX, RBX, OffR(rB));
                            EmitUpdateCRField(e, (instr >> 23) & 7u, true);
                            break;
                        case 266: // add
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Alu32RM(0x03, RAX, RBX, OffR(rB));
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 40: // subf (rB - rA)
                            e.Mov32RM(RAX, RBX, OffR(rB));
                            e.Alu32RM(0x2B, RAX, RBX, OffR(rA));
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 104: // neg
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Neg32(RAX);
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 28: // and
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            e.Alu32RM(0x23, RAX, RBX, OffR(rB));
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 444: // or / mr
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            if (rD != rB) e.Alu32RM(0x0B, RAX, RBX, OffR(rB));
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 316: // xor
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            e.Alu32RM(0x33, RAX, RBX, OffR(rB));
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 124: // nor
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            if (rD != rB) e.Alu32RM(0x0B, RAX, RBX, OffR(rB));
                            e.Not32(RAX);
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 60: // andc (rD & ~rB)
                            e.Mov32RM(RAX, RBX, OffR(rB));
                            e.Not32(RAX);
                            e.Alu32RM(0x23, RAX, RBX, OffR(rD));
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 24: // slw
                        case 536: // srw
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            e.Mov32RM(RCX, RBX, OffR(rB));
                            e.Alu32RI(4, RCX, 0x3Fu);
                            e.Shift64CL((xo10 == 24) ? 4 : 5, RAX); // shl/shr rax, cl (64-bit handles sh >= 32 -> 0)
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 824: { // srawi
                            uint32_t sh = rB;
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            if (sh == 0) {
                                e.Mov32MR(RBX, OffR(rA), RAX);
                                e.Mov32RM(RDX, RBX, OffXER());
                                e.Alu32RI(4, RDX, 0xDFFFFFFFu);
                                e.Mov32MR(RBX, OffXER(), RDX);
                            } else {
                                e.Mov32RR(R8, RAX);
                                e.Cdq(); // edx = (sv < 0) ? -1 : 0
                                e.Shift32RI(7, RAX, static_cast<uint8_t>(sh)); // sar eax, sh
                                e.Mov32MR(RBX, OffR(rA), RAX);
                                e.Alu32RR(0x21, RDX, R8); // and edx, orig
                                e.Test32RI(RDX, (1u << sh) - 1u);
                                EmitSetXERCarryFromFlag(e, 0x95u); // setnz
                            }
                            if (rc) EmitUpdateCR0(e);
                            break;
                        }
                        case 954: // extsb
                            e.EmitRex(false, RAX, 0, RBX); e.Emit8(0x0F); e.Emit8(0xBE); e.EmitModRM_Mem(RAX, RBX, OffR(rD));
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 922: // extsh
                            e.EmitRex(false, RAX, 0, RBX); e.Emit8(0x0F); e.Emit8(0xBF); e.EmitModRM_Mem(RAX, RBX, OffR(rD));
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 235: // mullw
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Imul32RM(RAX, RBX, OffR(rB));
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 75:  // mulhw
                        case 11:  // mulhwu
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Emit8(0xF7); e.EmitModRM_Mem((xo10 == 75u) ? 5u : 4u, RBX, OffR(rB));
                            e.Mov32RR(RAX, RDX);
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 459: { // divwu
                            e.Mov32RM(RCX, RBX, OffR(rB));
                            e.Mov32RI(RAX, 0u);
                            e.Test32RR(RCX, RCX);
                            size_t jZero = e.JccRel32(CC_Z);
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Alu32RR(0x31, RDX, RDX);
                            e.Emit8(0xF7); e.EmitModRM_Reg(6, RCX);
                            e.PatchRel32(jZero, e.pos);
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        }
                        case 491: { // divw
                            e.Mov32RM(RCX, RBX, OffR(rB));
                            e.Mov32RI(RAX, 0u);
                            e.Test32RR(RCX, RCX);
                            size_t jZero = e.JccRel32(CC_Z);
                            e.Mov32RM(RAX, RBX, OffR(rA));
                            e.Alu32RI(7, RAX, 0x80000000u);
                            size_t jOk = e.JccRel32(CC_NZ);
                            e.Alu32RI(7, RCX, 0xFFFFFFFFu);
                            size_t jOvf = e.JccRel32(CC_Z);
                            e.PatchRel32(jOk, e.pos);
                            e.Cdq();
                            e.Emit8(0xF7); e.EmitModRM_Reg(7, RCX);
                            size_t jDone = e.JmpRel32();
                            e.PatchRel32(jOvf, e.pos);
                            e.Mov32RI(RAX, 0u);
                            e.PatchRel32(jZero, e.pos);
                            e.PatchRel32(jDone, e.pos);
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        }
                        case 26: // cntlzw
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            e.Emit8(0x0F); e.Emit8(0xBD); e.EmitModRM_Reg(RAX, RAX); // bsr eax, eax
                            e.Mov32RI(RCX, 63u);
                            e.CmovCC32(0x44u, RAX, RCX); // cmovz -> 63
                            e.Alu32RI(6, RAX, 31u);      // xor eax, 31
                            e.Mov32MR(RBX, OffR(rA), RAX);
                            if (rc) EmitUpdateCR0(e);
                            break;
                        case 339: { // mfspr
                            uint32_t spr = (rB << 5) | rA;
                            int32_t sprOff = (spr == 8u) ? OffLR() : (spr == 9u ? OffCTR() : OffXER());
                            e.Mov32RM(RAX, RBX, sprOff);
                            e.Mov32MR(RBX, OffR(rD), RAX);
                            break;
                        }
                        case 467: { // mtspr
                            uint32_t spr = (rB << 5) | rA;
                            int32_t sprOff = (spr == 8u) ? OffLR() : (spr == 9u ? OffCTR() : OffXER());
                            e.Mov32RM(RAX, RBX, OffR(rD));
                            e.Mov32MR(RBX, sprOff, RAX);
                            break;
                        }
                        case 23:  EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 4, false, false, false); break; // lwzx
                        case 55:  EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 4, false, false, true);  break; // lwzux
                        case 151: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 4, true,  false, false); break; // stwx
                        case 183: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 4, true,  false, true);  break; // stwux
                        case 87:  EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 1, false, false, false); break; // lbzx
                        case 119: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 1, false, false, true);  break; // lbzux
                        case 215: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 1, true,  false, false); break; // stbx
                        case 247: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 1, true,  false, true);  break; // stbux
                        case 279: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 2, false, false, false); break; // lhzx
                        case 311: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 2, false, false, true);  break; // lhzux
                        case 343: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 2, false, true,  false); break; // lhax
                        case 375: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 2, false, true,  true);  break; // lhaux
                        case 407: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 2, true,  false, false); break; // sthx
                        case 439: EmitMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, 2, true,  false, true);  break; // sthux
                        case 535: case 567: case 599: case 631:
                        case 663: case 695: case 727: case 759: {
                            uint32_t k = (xo10 - 535u) >> 5;
                            EmitFpMemOp(e, exits, curPc, stepsOnBail, rD, rA, rB, 0, true, (k & 1u) != 0u, (k & 2u) != 0u, (k & 4u) != 0u);
                            break;
                        }
                    }
                    break;
                }
            }
        }

        // Fallthrough exit if execution can leave the end of the block sequentially.
        std::vector<size_t> chainPatches;
        std::vector<size_t> bailPatches;
        if (!endsWithUncondJump) {
            if (count > segStartIdx) e.Alu32RI(0, R12, count - segStartIdx);
            e.Mov32RI(RAX, blockEndPc);
            e.Alu32RR(0x31, R10, R10); // xor r10d, r10d (EXIT_NORMAL)
            if (!exits.empty()) chainPatches.push_back(e.JmpRel32());
        }

        for (size_t idx = 0; idx < exits.size(); ++idx) {
            const ExitStub& ex = exits[idx];
            e.PatchRel32(ex.jumpOff, e.pos);
            if (ex.addSteps > 0) e.Alu32RI(0, R12, ex.addSteps);
            if (ex.linkPc != 0) e.Mov32MI(RBX, OffLR(), ex.linkPc);
            if (ex.targetSrc == TARGET_LR)       e.Mov32RM(RAX, RBX, OffLR());
            else if (ex.targetSrc == TARGET_CTR) e.Mov32RM(RAX, RBX, OffCTR());
            else                                 e.Mov32RI(RAX, ex.targetPc);
            uint32_t reportedKind = (ex.exitKind == EXIT_BAIL) ? EXIT_NORMAL : ex.exitKind;
            if (reportedKind == EXIT_NORMAL) e.Alu32RR(0x31, R10, R10);
            else e.Mov32RI(R10, reportedKind);
            if (ex.exitKind == EXIT_BAIL) bailPatches.push_back(e.JmpRel32());
            else if (idx + 1 < exits.size()) chainPatches.push_back(e.JmpRel32());
        }

        // Direct block-to-block cache chaining: probe cache[SetIndex(eax)*4..+3] and jump to way.body.
        // Never chain EXIT_RETURN when callDepth <= 0 so callers outside JIT (DispatchIndirectBranch / interpCallStack) unwind cleanly.
        for (size_t off : chainPatches) e.PatchRel32(off, e.pos);
        e.Test32RR(RAX, RAX);
        bailPatches.push_back(e.JccRel32(CC_Z));
        e.Alu32RI(7, R12, kMaxBlockSteps);
        bailPatches.push_back(e.JccRel32(CC_AE));
        e.Alu32RI(7, R10, EXIT_RETURN);
        size_t jNotRetCheck = e.JccRel32(CC_NZ);
        e.Cmp32MI(R13, static_cast<int32_t>(offsetof(JitChainState, callDepth)), 0);
        bailPatches.push_back(e.JccRel32(CC_LE));
        e.PatchRel32(jNotRetCheck, e.pos);

        e.Mov32RR(RCX, RAX);
        e.Shift32RI(5, RCX, 2);
        e.Imul32RRI(RCX, RCX, 2654435761u);
        e.Shift32RI(5, RCX, 18);
        e.Alu32RI(4, RCX, kNumSets - 1u);
        e.Shift64RI(4, RCX, 7);
        e.Mov64RI(R8, reinterpret_cast<uintptr_t>(cache));
        e.Add64RR(R8, RCX);

        std::vector<size_t> hitPatches;
        for (uint32_t w = 0; w < kWays; ++w) {
            int32_t entryOff = static_cast<int32_t>(w * sizeof(JitEntry));
            e.Alu32RM(0x3B, RAX, R8, entryOff + static_cast<int32_t>(offsetof(JitEntry, pc)));
            size_t jNextWay = 0;
            if (w + 1 < kWays) jNextWay = e.JccRel32(CC_NZ);
            else bailPatches.push_back(e.JccRel32(CC_NZ));
            e.Mov64RM(R9, R8, entryOff + static_cast<int32_t>(offsetof(JitEntry, body)));
            e.Test64RR(R9, R9);
            bailPatches.push_back(e.JccRel32(CC_Z));
            if (w + 1 < kWays) hitPatches.push_back(e.JmpRel32());
            if (w + 1 < kWays) e.PatchRel32(jNextWay, e.pos);
        }

        for (size_t off : hitPatches) e.PatchRel32(off, e.pos);
        constexpr int32_t kCallDepthOff = static_cast<int32_t>(offsetof(JitChainState, callDepth));
        e.Alu32RI(7, R10, EXIT_CALL);
        size_t jNotCallDepth = e.JccRel32(CC_NZ);
        e.Add32MI(R13, kCallDepthOff, 1);
        e.JmpReg(R9);
        e.PatchRel32(jNotCallDepth, e.pos);
        e.Alu32RI(7, R10, EXIT_RETURN);
        size_t jNotRetDepth = e.JccRel32(CC_NZ);
        e.Add32MI(R13, kCallDepthOff, -1);
        e.PatchRel32(jNotRetDepth, e.pos);
        e.JmpReg(R9);

        for (size_t off : bailPatches) e.PatchRel32(off, e.pos);
        e.Mov64MR(R13, static_cast<int32_t>(offsetof(JitChainState, steps)), R12);
        e.Mov32MR(R13, static_cast<int32_t>(offsetof(JitChainState, exitKind)), R10);
        e.AddSubRsp32(true, 32);
        e.Pop(R13);
        e.Pop(R12);
        e.Pop(RDI);
        e.Pop(RSI);
        e.Pop(RBX);
        e.Ret();

        if (e.overflow) return nullptr;

        JitBlockFn fn = reinterpret_cast<JitBlockFn>(codeSlab + codeUsed);
        FlushInstructionCache(GetCurrentProcess(), static_cast<LPCVOID>(codeSlab + codeUsed), e.pos);
        codeUsed += (e.pos + 15u) & ~15u;
        return Insert(startPc, blockEndPc, fn, bodyPtr);
    }

    uint8_t*  codeSlab = nullptr;
    size_t    codeUsed = 0;
    uint32_t  evictCursor = 0;
    JitEntry* cache = nullptr;
    uint16_t* pageBlockCount = nullptr;
    uint64_t* pageLineMask = nullptr;
    void*     wgPipeOpaque = nullptr;
    WgPipeFn  wgPipeFn = nullptr;
};

} // namespace WiiPort
