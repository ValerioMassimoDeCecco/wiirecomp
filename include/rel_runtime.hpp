#pragma once
// Runtime integration for Nintendo REL modules.
//
// This header is included by generated game code after wii_runtime.hpp. It
// reads a REL from the mounted disc image (FST), copies it into MEM2, applies
// relocations and calls the module prolog. Set WII_REL_MODULE=<path-in-fst>
// to load a module at boot; games that call OSLink themselves can reuse
// LoadRelModuleFromMemory() from a hook.
//
// RSO modules are not supported.

#include "wii_runtime.hpp"
#include "rel_loader.hpp"
#include "iso_fs_reader.hpp"

namespace WiiPort {

inline uint32_t RelAlignUp(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

// Load a REL image that is already available in host memory.
// Returns false and logs the reason on malformed input or missing memory.
inline bool LoadRelModuleFromMemory(const uint8_t* data, size_t size, const std::string& name,
                                    bool callProlog = true) {
    if (!data || size < sizeof(RelHeaderRaw)) {
        Log("[REL] Modulo non valido: " + name);
        return false;
    }

    RelModuleLoader loader;
    if (!loader.Parse(data, size, name)) {
        Log("[REL] Parse fallito per " + name + ": " + loader.error);
        return false;
    }

    // Dedicated region at the top of MEM2 (below the 128 KB IPC buffer).
    // Each load reserves the module image/BSS plus a 64 KB scratch stack.
    static uint32_t s_relTop = 0x933E0000u;
    const uint32_t stackSize = 0x10000u;
    uint32_t imageSize = RelAlignUp((uint32_t)size, 32u);
    uint32_t bssSize = RelAlignUp(loader.header.bssSize, 32u);
    uint32_t footprint = imageSize + bssSize;
    if (footprint + stackSize + 0x1000u > s_relTop - 0x90000000u) {
        Log("[REL] Spazio MEM2 esaurito per " + name);
        return false;
    }

    uint32_t stackTop = (s_relTop - 16u) & ~15u;
    uint32_t moduleBase = (stackTop - stackSize - footprint) & ~31u;
    uint32_t bssBase = moduleBase + imageSize;
    if (moduleBase < 0x90001000u) {
        Log("[REL] Indirizzo di caricamento non valido per " + name);
        return false;
    }
    s_relTop = moduleBase;

    RelMemoryView memory{ g_Memory.mem1, MEM1_SIZE, g_Memory.mem2, MEM2_SIZE };
    if (!loader.Apply(memory, moduleBase, bssBase)) {
        Log("[REL] Rilocazione fallita per " + name + ": " + loader.error);
        return false;
    }

    char line[512];
    snprintf(line, sizeof(line),
             "[REL] Modulo %s ID=0x%08X base=0x%08X bss=0x%08X prolog=0x%08X reloc=%u",
             loader.moduleName.c_str(), loader.moduleId, loader.baseAddress, loader.bssAddress,
             loader.prologAddress, loader.relocationCount);
    Log(line);
    if (loader.skippedImports != 0) {
        Log("[REL] Import di altri REL non supportati, liste saltate: " + std::to_string(loader.skippedImports));
    }
    if (loader.unknownRelocations != 0) {
        Log("[REL] Rilocazioni di tipo sconosciuto saltate: " + std::to_string(loader.unknownRelocations));
    }

    if (callProlog && loader.prologAddress != 0) {
        PPCContext saved = g_GameContext;
        g_GameContext.r[1] = stackTop - 0x40u;
        g_GameContext.r[3] = loader.baseAddress;   // OSModuleInfo*
        g_GameContext.r[4] = loader.bssAddress;    // bss allocation
        g_GameContext.lr = 0;
        g_GameContext.pc = loader.prologAddress;
        g_Memory.DispatchIndirectBranch(&g_GameContext, loader.prologAddress);
        g_GameContext = saved;
    }
    return true;
}

// Read a REL from the mounted disc/FST and load it. Name may be
// "/modules/foo.rel", "modules/foo.rel" or just "foo.rel".
inline bool LoadRelModuleFromDisc(const std::string& name, bool callProlog = true) {
    if (!g_Memory.disc.isOpen || g_Memory.disc.fstData.empty()) {
        Log("[REL] Nessuna immagine disco/FST montata per " + name);
        return false;
    }

    WiiFileSystem vfs;
    if (!vfs.MountFromFST(g_Memory.disc.fstData.data(), g_Memory.disc.fstData.size(), 0)) {
        Log("[REL] Parsing FST fallito per " + name);
        return false;
    }
    vfs.SetDiscReader([](uint64_t offset, void* dst, uint32_t size) -> bool {
        return g_Memory.disc.ReadPartition(offset, dst, size);
    });

    std::vector<uint8_t> relBytes;
    if (!vfs.ReadFile(name, relBytes)) {
        Log("[REL] File non trovato nella FST: " + name);
        return false;
    }
    return LoadRelModuleFromMemory(relBytes.data(), relBytes.size(), name, callProlog);
}

} // namespace WiiPort
