#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "libogc_resolver.hpp"
#include "rel_runtime.hpp"
#include "wii_runtime.hpp"
#include "wiipack.hpp"

namespace WiiPort {
PPCContext g_GameContext;
}

using namespace WiiPort;

namespace {

uint32_t s_NativeHeap = 0x80600000u;
uint32_t s_ViRetraceHandlerAddr = 0;
int32_t  s_RetraceCountOff = 0;
uint32_t s_LastHeldKeys = 0;

uint32_t NativeAlloc(uint32_t align, uint32_t sz, bool zero) {
    if (align < 32u || (align & (align - 1u)) != 0 || align > 0x00100000u) align = 32u;
    if (sz == 0u) sz = 32u;
    uint32_t ptr = (s_NativeHeap + 4u + align - 1u) & ~(align - 1u);
    uint32_t end = (ptr + sz + 31u) & ~31u;
    s_NativeHeap = end;
    uint32_t chunkBytes = (end - (ptr - 4u)) & ~3u;
    g_Memory.Write32(ptr - 4u, chunkBytes | 1u);
    if (zero) {
        for (uint32_t i = 0; i < sz; ++i) g_Memory.Write8(ptr + i, 0);
    }
    return ptr;
}

void Hook_ReturnVoid(PPCContext*) {}
void Hook_ReturnZero(PPCContext* ctx) { ctx->r[3] = 0; }
void Hook_ReturnOne(PPCContext* ctx) { ctx->r[3] = 1; }
void Hook_Arena1Lo(PPCContext* ctx) { ctx->r[3] = g_Memory.arenaLo; }
void Hook_Arena1Hi(PPCContext* ctx) { ctx->r[3] = 0x80000000u + (uint32_t)MEM1_SIZE - 0x1000u; }
void Hook_DspInit(PPCContext* ctx) { g_Memory.dspMailReady = true; ctx->r[3] = 0; }
void Hook_GxDrawDone(PPCContext*) { g_Memory.gx.peStatus |= 0x000Cu; }
void Hook_Exit(PPCContext*) { Log("[EXIT] Richiesta uscita ordinata dal gioco."); }

void Hook_Malloc(PPCContext* ctx) { ctx->r[3] = NativeAlloc(32, ctx->r[3], true); }
void Hook_MallocR(PPCContext* ctx) { ctx->r[3] = NativeAlloc(32, ctx->r[4], true); }
void Hook_Calloc(PPCContext* ctx) { ctx->r[3] = NativeAlloc(32, ctx->r[3] * ctx->r[4], true); }
void Hook_CallocR(PPCContext* ctx) { ctx->r[3] = NativeAlloc(32, ctx->r[4] * ctx->r[5], true); }
void Hook_Memalign(PPCContext* ctx) { ctx->r[3] = NativeAlloc(ctx->r[3], ctx->r[4], true); }
void Hook_MemalignR(PPCContext* ctx) { ctx->r[3] = NativeAlloc(ctx->r[4], ctx->r[5], true); }
void Hook_LwpHeapAlloc(PPCContext* ctx) { ctx->r[3] = NativeAlloc(32, ctx->r[4], true); }

void Hook_SbrkR(PPCContext* ctx) {
    int32_t incr = (int32_t)ctx->r[4];
    uint32_t prev = s_NativeHeap;
    if (incr > 0) s_NativeHeap = (s_NativeHeap + (uint32_t)incr + 31u) & ~31u;
    ctx->r[3] = prev;
}

void Hook_WaitVSync(PPCContext* ctx) {
    if (s_ViRetraceHandlerAddr != 0) {
        PPCContext saved = *ctx;
        PPCContext cbCtx = *ctx;
        cbCtx.r[1] -= 64;
        cbCtx.r[3] = 4;
        cbCtx.r[4] = 0;
        cbCtx.lr = 0;
        g_Memory.Call(s_ViRetraceHandlerAddr, &cbCtx);
        *ctx = saved;
    } else if (s_RetraceCountOff != 0 && ctx->r[13] >= 0x80000000u && ctx->r[13] < 0x88000000u) {
        uint32_t off = (ctx->r[13] + (uint32_t)s_RetraceCountOff) & (MEM1_SIZE - 1);
        uint32_t val = WII_BYTESWAP32(*reinterpret_cast<uint32_t*>(g_Memory.mem1 + off));
        *reinterpret_cast<uint32_t*>(g_Memory.mem1 + off) = WII_BYTESWAP32(val + 1u);
    }
    ctx->r[3] = 1;
    g_Memory.frameReady = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
}

uint32_t ReadLibogcPadMask() {
    uint32_t cur = 0;
    const uint16_t bt = g_Memory.ios.btPadInput[0].buttons;
    if (bt & 0x0800u) cur |= 0x0008u; // A
    if (bt & 0x0400u) cur |= 0x0004u; // B
    if (bt & 0x0200u) cur |= 0x0002u; // 1
    if (bt & 0x0100u) cur |= 0x0001u; // 2
    if (bt & 0x8000u) cur |= 0x0080u; // HOME
    if (bt & 0x0001u) cur |= 0x0100u; // LEFT
    if (bt & 0x0002u) cur |= 0x0200u; // RIGHT
    if (bt & 0x0004u) cur |= 0x0400u; // DOWN
    if (bt & 0x0008u) cur |= 0x0800u; // UP
    if (bt & 0x0010u) cur |= 0x1000u; // PLUS
    if (bt & 0x1000u) cur |= 0x0010u; // MINUS
    return cur;
}

void Hook_WpadDown(PPCContext* ctx) {
    uint32_t cur = ReadLibogcPadMask();
    uint32_t down = cur & ~s_LastHeldKeys;
    s_LastHeldKeys = cur;
    ctx->r[3] = (ctx->r[3] == 0) ? down : 0;
}

void Hook_WpadHeld(PPCContext* ctx) {
    ctx->r[3] = (ctx->r[3] == 0) ? ReadLibogcPadMask() : 0;
}

bool FindR13Load(const DolExecutable& dol, uint32_t funcAddr, uint32_t maxWords, int rt, int32_t& outOff) {
    for (uint32_t i = 0; i < maxWords; ++i) {
        uint32_t w = 0;
        if (!dol.ReadInstruction(funcAddr + i * 4u, w)) return false;
        if ((w & 0xFC1F0000u) == 0x800D0000u) {
            int regD = (int)((w >> 21) & 31);
            if (rt < 0 || regD == rt) {
                outOff = (int16_t)(w & 0xFFFFu);
                return true;
            }
        }
    }
    return false;
}

uint32_t DetectViRetraceHandler(const DolExecutable& dol) {
    for (const auto& sec : dol.sections) {
        if (!sec.isText || sec.size < 128) continue;
        auto readW = [&](uint32_t byteOff) -> uint32_t {
            return ((uint32_t)sec.data[byteOff] << 24) | ((uint32_t)sec.data[byteOff + 1] << 16) |
                   ((uint32_t)sec.data[byteOff + 2] << 8) | sec.data[byteOff + 3];
        };
        for (uint32_t off = 0; off + 160 <= sec.size; off += 4) {
            uint32_t w = readW(off);
            if ((w & 0xFC00FFFFu) == 0x60002030u || (w & 0xFC00FFFFu) == 0x38002030u) {
                bool h34 = false, h38 = false, h3c = false;
                for (uint32_t k = 4; k <= 160 && off + k < sec.size; k += 4) {
                    uint32_t wk = readW(off + k);
                    if ((wk & 0xFC00FFFFu) == 0x60002034u || (wk & 0xFC00FFFFu) == 0x38002034u) h34 = true;
                    if ((wk & 0xFC00FFFFu) == 0x60002038u || (wk & 0xFC00FFFFu) == 0x38002038u) h38 = true;
                    if ((wk & 0xFC00FFFFu) == 0x6000203Cu || (wk & 0xFC00FFFFu) == 0x3800203Cu) h3c = true;
                }
                if (h34 && h38 && h3c) {
                    uint32_t cur = off;
                    while (cur >= 4 && (readW(cur) & 0xFFFF0000u) != 0x94210000u) cur -= 4;
                    if ((readW(cur) & 0xFFFF0000u) == 0x94210000u) {
                        if (cur >= 4 && readW(cur - 4) == 0x7C0802A6u) cur -= 4;
                        return sec.address + cur;
                    }
                }
            }
        }
    }
    return 0;
}

std::filesystem::path GetSelfExePath() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return (n > 0) ? std::filesystem::path(buf) : std::filesystem::current_path();
}

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path Utf8ToPath(const std::string& s) {
    if (s.empty()) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (wlen <= 0) return std::filesystem::path(s);
    std::wstring ws((size_t)wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), ws.data(), wlen);
    return std::filesystem::path(ws);
}

std::filesystem::path ResolveDiscFallback(const std::filesystem::path& stored, const std::filesystem::path& exePath) {
    std::error_code ec;
    if (!stored.empty() && std::filesystem::exists(stored, ec)) return stored;
    const auto exeDir = exePath.parent_path();
    if (!stored.empty()) {
        auto sameDir = exeDir / stored.filename();
        if (std::filesystem::exists(sameDir, ec)) return sameDir;
    }
    const auto stem = exePath.stem().wstring();
    for (const wchar_t* ext : { L".wbfs", L".iso", L".dol" }) {
        auto cand = exeDir / (stem + ext);
        if (std::filesystem::exists(cand, ec)) return cand;
    }
    return stored;
}

} // namespace

int StartRecompiledGame() {
    const auto selfExe = GetSelfExePath();
    const auto selfDir = selfExe.parent_path();
    DolExecutable dol;
    bool loaded = false;
    bool isDiscInput = false;

    WiiPackPayload pack;
    if (ReadPackedPayload(selfExe, pack)) {
        if (pack.kind == WiiPackKind::EmbeddedDol) {
            loaded = g_Memory.LoadDolFromMemory(pack.dolBytes.data(), pack.dolBytes.size(), PathToUtf8(selfExe.filename()), &dol);
        } else if (pack.kind == WiiPackKind::DiscPath) {
            auto discPath = ResolveDiscFallback(Utf8ToPath(pack.discPathUtf8), selfExe);
            isDiscInput = DiscImageReader::IsDiscImage(PathToUtf8(discPath));
            loaded = g_Memory.LoadDol(PathToUtf8(discPath), &dol);
        }
    }

    if (!loaded) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        std::filesystem::path argPath;
        if (argv && argc >= 2) argPath = argv[1];
        if (argv) LocalFree(argv);

        if (!argPath.empty()) {
            isDiscInput = DiscImageReader::IsDiscImage(PathToUtf8(argPath));
            loaded = g_Memory.LoadDol(PathToUtf8(argPath), &dol);
        } else {
            auto sidecar = selfDir / "boot.dol";
            std::error_code ec;
            std::string initial = std::filesystem::exists(sidecar, ec) ? PathToUtf8(sidecar) : "boot.dol";
            loaded = g_Memory.LoadDol(initial, &dol);
            isDiscInput = g_Memory.disc.isOpen;
        }
    }

    if (!loaded) {
        MessageBoxW(nullptr,
            L"Impossibile avviare il gioco Wii.\nVerifica che il file .wbfs/.iso/.dol sia accessibile.",
            L"WiiRecomp Runtime", MB_OK | MB_ICONERROR);
        return 1;
    }

    if (const char* relName = std::getenv("WII_REL_MODULE")) {
        if (relName[0]) LoadRelModuleFromDisc(relName);
    }

    const bool isRetailSdk = dol.ContainsAsciiTag("<< RVL_SDK") || isDiscInput || g_Memory.disc.isOpen;
    uint32_t detectedR2 = 0, detectedR13 = 0;
    uint32_t devkitStartAddr = 0;

    if (!isRetailSdk) {
        // Detect devkitPPC _start bootstrap and SDA bases (r2/r13).
        static constexpr uint8_t kStartSig[] = {
            0x94, 0x21, 0xFF, 0xF0, 0x7C, 0x08, 0x02, 0xA6,
            0x42, 0x9F, 0x00, 0x05, 0x93, 0xC1, 0x00, 0x08
        };
        for (const auto& sec : dol.sections) {
            if (!sec.isText) continue;
            if (devkitStartAddr == 0 && sec.size >= sizeof(kStartSig)) {
                for (uint32_t off = 0; off + sizeof(kStartSig) <= sec.size; off += 4) {
                    if (std::memcmp(&sec.data[off], kStartSig, sizeof(kStartSig)) == 0) {
                        devkitStartAddr = sec.address + off;
                        break;
                    }
                }
            }
            for (uint32_t off = 0; off + 8 <= sec.size; off += 4) {
                uint32_t w1 = ((uint32_t)sec.data[off] << 24) | ((uint32_t)sec.data[off + 1] << 16) |
                              ((uint32_t)sec.data[off + 2] << 8) | sec.data[off + 3];
                uint32_t w2 = ((uint32_t)sec.data[off + 4] << 24) | ((uint32_t)sec.data[off + 5] << 16) |
                              ((uint32_t)sec.data[off + 6] << 8) | sec.data[off + 7];
                if ((w1 & 0xFFFF0000u) == 0x3C400000u) {
                    if ((w2 & 0xFFFF0000u) == 0x60420000u) detectedR2 = ((w1 & 0xFFFFu) << 16) | (w2 & 0xFFFFu);
                    else if ((w2 & 0xFFFF0000u) == 0x38420000u) detectedR2 = ((w1 & 0xFFFFu) << 16) + (int16_t)(w2 & 0xFFFFu);
                }
                if ((w1 & 0xFFFF0000u) == 0x3DA00000u) {
                    if ((w2 & 0xFFFF0000u) == 0x61AD0000u) detectedR13 = ((w1 & 0xFFFFu) << 16) | (w2 & 0xFFFFu);
                    else if ((w2 & 0xFFFF0000u) == 0x39AD0000u) detectedR13 = ((w1 & 0xFFFFu) << 16) + (int16_t)(w2 & 0xFFFFu);
                }
            }
        }

        s_NativeHeap = ((std::max)(0x80600000u, g_Memory.arenaLo + 0x00100000u) + 31u) & ~31u;
        LibogcResolveResult libogc = ResolveLibogcSymbols(dol);
        auto regHook = [&](const char* key, void (*fn)(PPCContext*)) {
            if (libogc.Has(key)) g_Memory.RegisterFunction(libogc.Get(key), fn);
        };
        regHook("init_user_rt", Hook_ReturnVoid);
        regHook("init_array", Hook_ReturnVoid);
        regHook("register_frame", Hook_ReturnVoid);
        if (libogc.sameLayoutAsReference && dol.IsCodeAddress(0x80004170u)) {
            g_Memory.RegisterFunction(0x80004170u, Hook_ReturnVoid);
        }
        regHook("vi_write_i2c", Hook_ReturnVoid);
        regHook("vi_init_encoder", Hook_ReturnVoid);
        regHook("arena1lo", Hook_Arena1Lo);
        regHook("arena1hi", Hook_Arena1Hi);
        regHook("subsys_init", Hook_ReturnVoid);
        regHook("lwp_heap_alloc", Hook_LwpHeapAlloc);
        regHook("lwp_dispatch_a", Hook_ReturnVoid);
        regHook("lwp_dispatch_b", Hook_ReturnVoid);
        regHook("lwp_misc", Hook_ReturnZero);
        regHook("wpad_init", Hook_ReturnZero);
        regHook("wpad_a", Hook_ReturnOne);
        regHook("wpad_b", Hook_WpadDown);
        regHook("wpad_c", Hook_WpadHeld);
        regHook("wpad_d", Hook_ReturnZero);
        regHook("ipc_a", Hook_ReturnZero);
        regHook("ipc_b", Hook_ReturnVoid);
        regHook("ipc_init", Hook_ReturnZero);
        regHook("dsp_init", Hook_DspInit);
        regHook("gx_drawdone", Hook_GxDrawDone);
        regHook("sys_init", Hook_ReturnVoid);
        regHook("memalign", Hook_Memalign);
        regHook("memalign_r", Hook_MemalignR);
        regHook("free", Hook_ReturnVoid);
        regHook("free_r", Hook_ReturnVoid);
        regHook("exit", Hook_Exit);
        regHook("sbrk_r", Hook_SbrkR);
        regHook("calloc", Hook_Calloc);
        regHook("calloc_r", Hook_CallocR);
        regHook("malloc", Hook_Malloc);
        regHook("malloc_r", Hook_MallocR);

        s_ViRetraceHandlerAddr = DetectViRetraceHandler(dol);
        if (libogc.Has("video_waitvsync")) {
            uint32_t vsAddr = libogc.Get("video_waitvsync");
            FindR13Load(dol, vsAddr, 32, -1, s_RetraceCountOff);
            g_Memory.RegisterFunction(vsAddr, Hook_WaitVSync);
        }

        const uint32_t newHi = 0x80000000u + (uint32_t)MEM1_SIZE - 0x1000u;
        if (detectedR13 != 0) {
            int32_t loOff = 0, hiOff = 0;
            if (libogc.Has("arena1lo") && libogc.Has("arena1hi") &&
                FindR13Load(dol, libogc.Get("arena1lo"), 16, 3, loOff) &&
                FindR13Load(dol, libogc.Get("arena1hi"), 16, 3, hiOff)) {
                g_Memory.Write32(detectedR13 + (uint32_t)loOff, g_Memory.arenaLo);
                g_Memory.Write32(detectedR13 + (uint32_t)hiOff, newHi);
            }
            if (libogc.sameLayoutAsReference) {
                g_Memory.Write32(detectedR13 + 132u, 0xDEADBEEFu);
                g_Memory.Write32(detectedR13 + 144u, 0x00000001u);
                g_Memory.Write32(detectedR13 + 552u, newHi);
                g_Memory.Write32(detectedR13 + 556u, g_Memory.arenaLo);
                g_Memory.Write32(detectedR13 + 580u, 0x90002000u);
                g_Memory.Write32(detectedR13 + 576u, 0x933E0000u);
            }
        }
        LogConsole("[STANDALONE] Modalita' Homebrew JIT + libogc (" + std::to_string(libogc.addr.size()) + " hook)");
    } else {
        LogConsole("[STANDALONE] Modalita' Retail RVL_SDK JIT attiva.");
    }

    PPCContext& ctx = g_GameContext;
    g_Memory.EnsureBootFiber();
    ctx.Reset();
    ctx.r[1] = isRetailSdk ? 0x81700000u : 0x87FFF000u;
    if (!isRetailSdk) {
        if (detectedR2) ctx.r[2] = detectedR2;
        if (detectedR13) ctx.r[13] = detectedR13;
    }

    Log("[STANDALONE] Avvio JIT da EntryPoint " + HexStr(g_Memory.entryPoint));
    g_Memory.DispatchIndirectBranch(&ctx, g_Memory.entryPoint);
    if (devkitStartAddr != 0 && devkitStartAddr != g_Memory.entryPoint) {
        ctx.r[1] = 0x87FFF000u;
        if (detectedR2) ctx.r[2] = detectedR2;
        if (detectedR13) ctx.r[13] = detectedR13;
        Log("[STANDALONE] Avvio devkitPPC _start a " + HexStr(devkitStartAddr));
        g_Memory.DispatchIndirectBranch(&ctx, devkitStartAddr);
    }
    return 0;
}
