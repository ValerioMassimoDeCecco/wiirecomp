#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>
#include <fstream>
#include <iostream>
#include <algorithm>
#include "wii_types.hpp"

namespace WiiPort {

// -----------------------------------------------------------------------------
// Nintendo REL (relocatable module) loader.
//
// The loader keeps the whole REL image in the guest memory area chosen by the
// caller. Section addresses are derived from the section table:
//   - section offset != 0 -> loadAddress + (offset & ~1)
//   - section offset == 0 -> bssAddress (the single uninitialized section)
//
// Relocations are parsed through the import table, exactly like OSLink does.
// Import module 0 means "main.dol" (the addend is already an absolute address);
// an import whose ID equals the module ID means "this REL" (the addend is
// relative to the target section). Other imported RELs are skipped because
// this runtime does not link multiple RELs together yet.
// -----------------------------------------------------------------------------

#pragma pack(push, 1)
struct RelHeaderRaw {
    uint32_t id;
    uint32_t next;
    uint32_t prev;
    uint32_t numSections;
    uint32_t sectionInfoOffset;
    uint32_t nameOffset;
    uint32_t nameSize;
    uint32_t version;
    uint32_t bssSize;
    uint32_t relOffset;
    uint32_t impOffset;
    uint32_t impSize;
    uint8_t  prologSection;
    uint8_t  epilogSection;
    uint8_t  unresolvedSection;
    uint8_t  bssSection;
    uint32_t prologOffset;
    uint32_t epilogOffset;
    uint32_t unresolvedOffset;
};

struct RelSectionInfoRaw {
    uint32_t offset; // bit 0 = executable, remaining bits = file offset
    uint32_t size;
};

struct RelImportRaw {
    uint32_t moduleId;
    uint32_t relOffset;
};

struct RelocationEntryRaw {
    uint16_t offset;
    uint8_t  type;
    uint8_t  section;
    uint32_t addend;
};
#pragma pack(pop)

// Guest-memory window used by the loader. mem1/mem2 are the host copies of the
// two Wii memory regions; addresses may use either the virtual or physical
// alias for each region.
struct RelMemoryView {
    uint8_t* mem1 = nullptr;
    size_t   mem1Size = 0;
    uint8_t* mem2 = nullptr;
    size_t   mem2Size = 0;

    uint8_t* Resolve(uint32_t address, size_t length) const {
        auto InRange = [&](uint32_t base, size_t size, uint8_t* ptr) -> uint8_t* {
            if (!ptr) return nullptr;
            if (address < base) return nullptr;
            uint64_t offset = (uint64_t)(address - base);
            if (offset + length > size) return nullptr;
            return ptr + offset;
        };
        if (uint8_t* p = InRange(0x80000000u, mem1Size, mem1)) return p;
        if (uint8_t* p = InRange(0x00000000u, mem1Size, mem1)) return p;
        if (uint8_t* p = InRange(0x90000000u, mem2Size, mem2)) return p;
        if (uint8_t* p = InRange(0x10000000u, mem2Size, mem2)) return p;
        return nullptr;
    }
};

class RelModuleLoader {
public:
    RelHeaderRaw header{};
    std::vector<uint8_t> rawBuffer;
    std::vector<uint32_t> sectionFileOffsets;
    std::vector<uint32_t> sectionSizes;
    std::vector<uint32_t> sectionAddresses;

    uint32_t moduleId = 0;
    uint32_t baseAddress = 0;
    uint32_t bssAddress = 0;
    uint32_t prologAddress = 0;
    uint32_t epilogAddress = 0;
    uint32_t relocationCount = 0;
    uint32_t skippedImports = 0;
    uint32_t unknownRelocations = 0;
    std::string moduleName;
    std::string error;

    static inline uint16_t Be16(const uint8_t* p) {
        return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
    }
    static inline uint32_t Be32(const uint8_t* p) {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | p[3];
    }
    static inline void PutBe16(uint8_t* p, uint16_t v) {
        p[0] = (uint8_t)(v >> 8);
        p[1] = (uint8_t)(v);
    }
    static inline void PutBe32(uint8_t* p, uint32_t v) {
        p[0] = (uint8_t)(v >> 24);
        p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >> 8);
        p[3] = (uint8_t)(v);
    }

    bool LoadFromFile(const std::string& path, const std::string& displayName = "") {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            error = "impossibile aprire " + path;
            return false;
        }
        file.seekg(0, std::ios::end);
        std::streamoff length = file.tellg();
        file.seekg(0, std::ios::beg);
        if (length <= 0) {
            error = "file REL vuoto: " + path;
            return false;
        }
        std::vector<uint8_t> data((size_t)length);
        if (!file.read(reinterpret_cast<char*>(data.data()), length)) {
            error = "lettura REL fallita: " + path;
            return false;
        }
        return Parse(data.data(), data.size(), displayName.empty() ? path : displayName);
    }

    bool Parse(const uint8_t* data, size_t size, const std::string& name) {
        error.clear();
        rawBuffer.clear();
        sectionFileOffsets.clear();
        sectionSizes.clear();
        sectionAddresses.clear();
        relocationCount = 0;
        skippedImports = 0;
        unknownRelocations = 0;
        baseAddress = 0;
        bssAddress = 0;
        prologAddress = 0;
        epilogAddress = 0;
        moduleName = name;

        if (!data || size < sizeof(RelHeaderRaw)) {
            error = "intestazione REL troncata";
            return false;
        }
        rawBuffer.assign(data, data + size);

        header.id                = Be32(data + 0x00);
        header.next              = Be32(data + 0x04);
        header.prev              = Be32(data + 0x08);
        header.numSections       = Be32(data + 0x0C);
        header.sectionInfoOffset = Be32(data + 0x10);
        header.nameOffset        = Be32(data + 0x14);
        header.nameSize          = Be32(data + 0x18);
        header.version           = Be32(data + 0x1C);
        header.bssSize           = Be32(data + 0x20);
        header.relOffset         = Be32(data + 0x24);
        header.impOffset         = Be32(data + 0x28);
        header.impSize           = Be32(data + 0x2C);
        header.prologSection     = data[0x30];
        header.epilogSection     = data[0x31];
        header.unresolvedSection = data[0x32];
        header.bssSection        = data[0x33];
        header.prologOffset      = Be32(data + 0x34);
        header.epilogOffset      = Be32(data + 0x38);
        header.unresolvedOffset  = Be32(data + 0x3C);

        moduleId = header.id;
        if (moduleId == 0) {
            error = "module ID nullo";
            return false;
        }
        if (header.numSections == 0 || header.numSections > 64) {
            error = "numero sezioni non valido: " + std::to_string(header.numSections);
            return false;
        }
        if ((uint64_t)header.sectionInfoOffset + (uint64_t)header.numSections * sizeof(RelSectionInfoRaw) > size) {
            error = "tabella sezioni fuori dal file";
            return false;
        }
        if (header.bssSize > 64u * 1024u * 1024u) {
            error = "dimensione BSS non valida";
            return false;
        }
        if (header.bssSection >= header.numSections) {
            error = "indice BSS non valido";
            return false;
        }
        if (header.prologSection >= header.numSections) {
            error = "indice prolog non valido";
            return false;
        }

        sectionFileOffsets.resize(header.numSections);
        sectionSizes.resize(header.numSections);
        for (uint32_t i = 0; i < header.numSections; ++i) {
            const uint8_t* entry = data + header.sectionInfoOffset + i * sizeof(RelSectionInfoRaw);
            uint32_t rawOffset = Be32(entry + 0);
            uint32_t rawSize = Be32(entry + 4);
            sectionSizes[i] = rawSize;
            uint32_t offset = rawOffset & ~1u;
            sectionFileOffsets[i] = offset;
            if (rawSize != 0) {
                if (offset >= size || (uint64_t)offset + rawSize > size) {
                    error = "sezione " + std::to_string(i) + " fuori dal file";
                    return false;
                }
            }
        }

        if (header.nameOffset != 0 && header.nameSize != 0) {
            if ((uint64_t)header.nameOffset + header.nameSize <= size) {
                std::string embedded(reinterpret_cast<const char*>(data + header.nameOffset), header.nameSize);
                size_t zero = embedded.find('\0');
                if (zero != std::string::npos) embedded.resize(zero);
                if (!embedded.empty()) moduleName = embedded;
            }
        }
        if (moduleName.empty()) moduleName = name;

        return true;
    }

    // Copy the REL image into guest memory, resolve the section table and apply
    // every relocation list. bssAddress may be 0, in which case BSS is placed
    // immediately after the image (32-byte aligned).
    bool Apply(const RelMemoryView& memory, uint32_t loadAddress, uint32_t bssAddressIn = 0) {
        if (rawBuffer.empty()) {
            error = "nessun modulo REL caricato";
            return false;
        }
        baseAddress = loadAddress;
        bssAddress = bssAddressIn ? bssAddressIn : ((loadAddress + (uint32_t)rawBuffer.size() + 31u) & ~31u);

        uint8_t* image = memory.Resolve(loadAddress, rawBuffer.size());
        if (!image) {
            error = "immagine REL fuori dalla memoria guest";
            return false;
        }
        std::memcpy(image, rawBuffer.data(), rawBuffer.size());

        uint8_t* bss = nullptr;
        if (header.bssSize != 0) {
            bss = memory.Resolve(bssAddress, header.bssSize);
            if (!bss) {
                error = "BSS REL fuori dalla memoria guest";
                return false;
            }
            std::memset(bss, 0, header.bssSize);
        }

        sectionAddresses.assign(header.numSections, 0);
        for (uint32_t i = 0; i < header.numSections; ++i) {
            uint32_t offset = sectionFileOffsets[i];
            if (offset == 0) {
                sectionAddresses[i] = bssAddress;
            } else {
                sectionAddresses[i] = loadAddress + offset;
            }
        }

        if (header.impOffset != 0 && header.impSize != 0) {
            if ((uint64_t)header.impOffset + header.impSize > rawBuffer.size() ||
                (header.impSize % sizeof(RelImportRaw)) != 0) {
                error = "tabella import REL non valida";
                return false;
            }
            for (uint32_t off = header.impOffset; off + sizeof(RelImportRaw) <= header.impOffset + header.impSize;
                 off += sizeof(RelImportRaw)) {
                uint32_t importId = Be32(rawBuffer.data() + off);
                uint32_t relOffset = Be32(rawBuffer.data() + off + 4);
                if (importId != 0 && importId != moduleId) {
                    ++skippedImports;
                    continue;
                }
                if (relOffset == 0) continue; // nessuna rilocazione per questo import
                if (!ApplyRelocationList(memory, relOffset, importId)) return false;
            }
        } else if (header.relOffset != 0) {
            // Legacy/single-import REL: the relocation stream belongs to this module.
            if (!ApplyRelocationList(memory, header.relOffset, moduleId)) return false;
        }

        prologAddress = (header.prologSection != 0)
                            ? SectionAddress(header.prologSection) + header.prologOffset
                            : 0;
        epilogAddress = (header.epilogSection != 0)
                            ? SectionAddress(header.epilogSection) + header.epilogOffset
                            : 0;
        return true;
    }

    uint32_t SectionAddress(uint32_t index) const {
        return (index < sectionAddresses.size()) ? sectionAddresses[index] : 0;
    }

private:
    bool ApplyRelocationList(const RelMemoryView& memory, uint32_t listOffset, uint32_t importId) {
        if (listOffset == 0) return true; // lista assente
        if (listOffset >= rawBuffer.size()) {
            error = "offset lista rilocazioni non valido";
            return false;
        }
        size_t cursor = listOffset;
        int32_t currentSection = -1;
        uint32_t writeOffset = 0;

        while (cursor + sizeof(RelocationEntryRaw) <= rawBuffer.size()) {
            const uint8_t* entry = rawBuffer.data() + cursor;
            uint16_t delta = Be16(entry + 0);
            uint8_t type = entry[2];
            uint8_t section = entry[3];
            uint32_t addend = Be32(entry + 4);
            cursor += sizeof(RelocationEntryRaw);
            writeOffset += delta;

            if (type == 203) { // R_RVL_STOP / R_DOLPHIN_END
                return true;
            }
            if (type == 201) { // R_RVL_NONE / R_DOLPHIN_NOP
                continue;
            }
            if (type == 202) { // R_RVL_SECT / R_DOLPHIN_SECTION
                if (section >= header.numSections) {
                    error = "sezione di rilocazione non valida";
                    return false;
                }
                currentSection = (int32_t)section;
                writeOffset = 0;
                continue;
            }
            if (currentSection < 0) {
                error = "rilocazione prima del marcatore di sezione";
                return false;
            }
            if (type == 0) continue; // R_PPC_NONE

            if (importId != 0 && importId != moduleId) {
                ++skippedImports;
                continue;
            }

            uint32_t patchAddress = SectionAddress((uint32_t)currentSection) + writeOffset;
            if (!ApplyOne(memory, patchAddress, type, section, addend, importId)) {
                return false;
            }
            ++relocationCount;
        }

        error = "lista rilocazioni senza terminatore 203";
        return false;
    }

    bool ApplyOne(const RelMemoryView& memory, uint32_t patchAddress, uint8_t type,
                  uint8_t targetSection, uint32_t addend, uint32_t importId) {
        const size_t patchSize = (type >= 3 && type <= 6) ? 2u : 4u;
        uint8_t* patch = memory.Resolve(patchAddress, patchSize);
        if (!patch) {
            error = "destinazione rilocazione fuori dalla memoria guest";
            return false;
        }

        uint32_t symbolAddress = addend;
        if (importId != 0) {
            if (targetSection >= header.numSections) {
                error = "sezione simbolo non valida";
                return false;
            }
            symbolAddress = SectionAddress(targetSection) + addend;
        }

        uint32_t word = (patchSize == 4) ? Be32(patch) : 0u;
        switch (type) {
            case 1: // R_PPC_ADDR32
                PutBe32(patch, symbolAddress);
                break;
            case 2: // R_PPC_ADDR24
                PutBe32(patch, (word & ~0x03FFFFFCu) | (symbolAddress & 0x03FFFFFCu));
                break;
            case 3: // R_PPC_ADDR16
            case 4: // R_PPC_ADDR16_LO
                PutBe16(patch, (uint16_t)(symbolAddress & 0xFFFFu));
                break;
            case 5: // R_PPC_ADDR16_HI
                PutBe16(patch, (uint16_t)((symbolAddress >> 16) & 0xFFFFu));
                break;
            case 6: // R_PPC_ADDR16_HA
                PutBe16(patch, (uint16_t)(((symbolAddress >> 16) + ((symbolAddress & 0x8000u) ? 1u : 0u)) & 0xFFFFu));
                break;
            case 7: // R_PPC_ADDR14
                PutBe32(patch, (word & ~0xFFFCu) | (symbolAddress & 0xFFFCu));
                break;
            case 8: // R_PPC_ADDR14_BRTAKEN
                PutBe32(patch, (word & ~0xFFFCu) | (symbolAddress & 0xFFFCu) | 0x00200000u);
                break;
            case 9: // R_PPC_ADDR14_BRNTAKEN
                PutBe32(patch, ((word & ~0xFFFCu) | (symbolAddress & 0xFFFCu)) & ~0x00200000u);
                break;
            case 10: { // R_PPC_REL24
                int32_t delta = (int32_t)symbolAddress - (int32_t)patchAddress;
                PutBe32(patch, (word & ~0x03FFFFFCu) | ((uint32_t)delta & 0x03FFFFFCu));
                break;
            }
            case 11: { // R_PPC_REL14
                int32_t delta = (int32_t)symbolAddress - (int32_t)patchAddress;
                PutBe32(patch, (word & ~0xFFFCu) | ((uint32_t)delta & 0xFFFCu));
                break;
            }
            case 12: { // R_PPC_REL14_BRTAKEN
                int32_t delta = (int32_t)symbolAddress - (int32_t)patchAddress;
                PutBe32(patch, (word & ~0xFFFCu) | ((uint32_t)delta & 0xFFFCu) | 0x00200000u);
                break;
            }
            case 13: { // R_PPC_REL14_BRNTAKEN
                int32_t delta = (int32_t)symbolAddress - (int32_t)patchAddress;
                uint32_t value = (word & ~0xFFFCu) | ((uint32_t)delta & 0xFFFCu);
                PutBe32(patch, value & ~0x00200000u);
                break;
            }
            default:
                ++unknownRelocations;
                break;
        }
        return true;
    }
};

} // namespace WiiPort
