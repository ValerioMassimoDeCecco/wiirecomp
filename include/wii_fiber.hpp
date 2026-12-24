#pragma once
// Astrazione fiber cooperativi usata dal runtime per l'emulazione OSThread.
// - Windows: Win32 Fibers (CreateFiber/SwitchToFiber/...), semantica invariata.
// - Linux/Ubuntu: ucontext (makecontext/swapcontext) con stack dedicato da 2 MB.
// L'interfaccia pubblica usa il prefisso WiiFiber* cosi' il runtime non dipende
// piu' direttamente da <windows.h>.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "wii_platform.hpp"

#if defined(_WIN32)
#include <windows.h>

namespace WiiPort {

using WiiFiber = void*;
using WiiFiberEntry = void (*)(void*);

struct WiiFiberStartData {
    WiiFiberEntry fn = nullptr;
    void* param = nullptr;
};

inline DWORD WINAPI WiiFiberWinTrampoline(LPVOID lp) {
    auto* sd = static_cast<WiiFiberStartData*>(lp);
    if (!sd) return 0;
    WiiFiberEntry fn = sd->fn;
    void* param = sd->param;
    delete sd;
    if (fn) fn(param);
    return 0;
}

inline WiiFiber WiiFiberCreate(WiiFiberEntry fn, void* param, size_t stackSize = 2 * 1024 * 1024) {
    auto* sd = new WiiFiberStartData{ fn, param };
    LPVOID h = CreateFiber(stackSize, WiiFiberWinTrampoline, sd);
    if (!h) delete sd;
    return h;
}

inline void WiiFiberDelete(WiiFiber f) {
    if (f) DeleteFiber(f);
}

inline WiiFiber WiiFiberConvertThreadToFiber(void* param = nullptr) {
    if (IsThreadAFiber()) return GetCurrentFiber();
    return ConvertThreadToFiber(param);
}

inline bool WiiFiberIsThreadAFiber() { return IsThreadAFiber() != FALSE; }
inline WiiFiber WiiFiberCurrent() { return GetCurrentFiber(); }
inline void WiiFiberSwitch(WiiFiber f) { if (f) SwitchToFiber(f); }

} // namespace WiiPort

#else // !_WIN32

#include <ucontext.h>

namespace WiiPort {

struct WiiFiberImpl {
    ucontext_t ctx{};
    std::vector<uint8_t> stack;
    void (*fn)(void*) = nullptr;
    void* param = nullptr;
    bool isThreadRoot = false;
};

using WiiFiber = WiiFiberImpl*;
using WiiFiberEntry = void (*)(void*);

inline thread_local WiiFiber g_CurrentWiiFiber = nullptr;
inline thread_local WiiFiber g_WiiFiberThreadRoot = nullptr;

inline void WiiFiberLinuxEntry(uint32_t lo, uint32_t hi) {
    uintptr_t p = (uintptr_t)(((uint64_t)hi << 32) | (uint64_t)lo);
    WiiFiber f = reinterpret_cast<WiiFiber>(p);
    if (f && f->fn) f->fn(f->param);
    // Le trampoline del runtime non ritornano mai; ramo difensivo.
    if (g_WiiFiberThreadRoot) setcontext(&g_WiiFiberThreadRoot->ctx);
    _exit(0);
}

inline WiiFiber WiiFiberCreate(WiiFiberEntry fn, void* param, size_t stackSize = 2 * 1024 * 1024) {
    auto* f = new WiiFiberImpl();
    f->fn = fn;
    f->param = param;
    f->stack.resize(stackSize ? stackSize : (2 * 1024 * 1024));
    if (getcontext(&f->ctx) != 0) {
        delete f;
        return nullptr;
    }
    f->ctx.uc_stack.ss_sp = f->stack.data();
    f->ctx.uc_stack.ss_size = f->stack.size();
    f->ctx.uc_link = nullptr;
    uintptr_t p = reinterpret_cast<uintptr_t>(f);
    makecontext(&f->ctx, reinterpret_cast<void (*)()>(WiiFiberLinuxEntry), 2,
                (unsigned int)(p & 0xFFFFFFFFu), (unsigned int)((p >> 32) & 0xFFFFFFFFu));
    return f;
}

inline void WiiFiberDelete(WiiFiber f) {
    if (f && !f->isThreadRoot) delete f;
}

inline WiiFiber WiiFiberConvertThreadToFiber(void* = nullptr) {
    if (g_CurrentWiiFiber) return g_CurrentWiiFiber;
    auto* f = new WiiFiberImpl();
    f->isThreadRoot = true;
    getcontext(&f->ctx);
    g_CurrentWiiFiber = f;
    g_WiiFiberThreadRoot = f;
    return f;
}

inline bool WiiFiberIsThreadAFiber() { return g_CurrentWiiFiber != nullptr; }
inline WiiFiber WiiFiberCurrent() { return g_CurrentWiiFiber; }

inline void WiiFiberSwitch(WiiFiber to) {
    if (!to) return;
    WiiFiber from = g_CurrentWiiFiber;
    if (!from) from = WiiFiberConvertThreadToFiber(nullptr);
    if (from == to) return;
    g_CurrentWiiFiber = to;
    swapcontext(&from->ctx, &to->ctx);
}

} // namespace WiiPort

#endif // _WIN32
