#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include "rel_loader.hpp"

namespace WiiPort {

// -----------------------------------------------------------------------------
// Nintendo RSO (shared object) loader.
// Header 0x58, section info table, internal/external relocation tables
// (12-byte entries: file offset of patch, u24 symbol id, u8 type, symbol
// offset) and explicit export/import symbol tables resolved by name.
// External symbols are resolved through a caller-provided name->address map
// (typically the exports of previously loaded RSOs and the DOL SEL table);
// unresolved imports are counted and left unpatched, like REL imports of
// other modules.
// -----------------------------------------------------------------------------
#pragma pack(push, 1)
struct RsoHeaderRaw {
    uint32_t next;
    uint32_t prev;
    uint32_t numSections;
    uint32_t sectionInfoOffset;
    uint32_t nameOffset;
    uint32_t nameSize;
    uint32_t version;
    uint32_t bssSize;
    uint8_t prologSection;
    uint8_t epilogSection;
    uint8_t unresolvedSection;
    uint8_t bssSection;
    uint32_t prologOffset;
    uint32_t epilogOffset;
    uint32_t unresolvedOffset;
    uint32_t relIntOffset;
    uint32_t relIntSize;
    uint32_t relExtOffset;
    uint32_t relExtSize;
    uint32_t expSymOffset;
    uint32_t expSymSize;
    uint32_t expSymNamesOffset;
    uint32_t impSymOffset;
    uint32_t impSymSize;
    uint32_t impSymNamesOffset;
};
#pragma pack(pop)
static_assert(sizeof(RsoHeaderRaw) == 0x58, "RSO header must be 0x58 bytes");

class RsoModuleLoader {
public:
    RsoHeaderRaw header{};
    std::vector<uint8_t> rawBuffer;
    std::vector<uint32_t> sectionFileOffsets;
    std::vector<uint32_t> sectionSizes;
    std::vector<uint32_t> sectionAddresses;
    std::vector<std::string> importSymbols;
    std::vector<std::string> exportSymbols;

    uint32_t baseAddress = 0;
    uint32_t bssAddress = 0;
    uint32_t prologAddress = 0;
    uint32_t epilogAddress = 0;
    uint32_t unresolvedAddress = 0;
    uint32_t relocationCount = 0;
    uint32_t skippedImports = 0;
    uint32_t unknownRelocations = 0;
    std::string moduleName;
    std::string error;

    static inline uint16_t Be16(const uint8_t* p) { return RelModuleLoader::Be16(p); }
    static inline uint32_t Be32(const uint8_t* p) { return RelModuleLoader::Be32(p); }
    static inline void PutBe16(uint8_t* p, uint16_t v) { RelModuleLoader::PutBe16(p, v); }
    static inline void PutBe32(uint8_t* p, uint32_t v) { RelModuleLoader::PutBe32(p, v); }

    bool Parse(const uint8_t* data, size_t size, const std::string& name) {
        error.clear();
        rawBuffer.clear();
        sectionFileOffsets.clear();
        sectionSizes.clear();
        sectionAddresses.clear();
        importSymbols.clear();
        exportSymbols.clear();
        relocationCount = skippedImports = unknownRelocations = 0;
        baseAddress = bssAddress = prologAddress = epilogAddress = unresolvedAddress = 0;
        moduleName = name;

        if (!data || size < sizeof(RsoHeaderRaw)) {
            error = "intestazione RSO troncata";
            return false;
        }
        rawBuffer.assign(data, data + size);
        header.next = Be32(data + 0x00);
        header.prev = Be32(data + 0x04);
        header.numSections = Be32(data + 0x08);
        header.sectionInfoOffset = Be32(data + 0x0C);
        header.nameOffset = Be32(data + 0x10);
        header.nameSize = Be32(data + 0x14);
        header.version = Be32(data + 0x18);
        header.bssSize = Be32(data + 0x1C);
        header.prologSection = data[0x20];
        header.epilogSection = data[0x21];
        header.unresolvedSection = data[0x22];
        header.bssSection = data[0x23];
        header.prologOffset = Be32(data + 0x24);
        header.epilogOffset = Be32(data + 0x28);
        header.unresolvedOffset = Be32(data + 0x2C);
        header.relIntOffset = Be32(data + 0x30);
        header.relIntSize = Be32(data + 0x34);
        header.relExtOffset = Be32(data + 0x38);
        header.relExtSize = Be32(data + 0x3C);
        header.expSymOffset = Be32(data + 0x40);
        header.expSymSize = Be32(data + 0x44);
        header.expSymNamesOffset = Be32(data + 0x48);
        header.impSymOffset = Be32(data + 0x4C);
        header.impSymSize = Be32(data + 0x50);
        header.impSymNamesOffset = Be32(data + 0x54);

        if (header.numSections == 0 || header.numSections > 64) {
            error = "numero sezioni RSO non valido";
            return false;
        }
        if ((uint64_t)header.sectionInfoOffset + (uint64_t)header.numSections * 8u > size) {
            error = "tabella sezioni RSO fuori dal file";
            return false;
        }
        auto tableOk = [&](uint32_t off, uint32_t sz, uint32_t entrySize) {
            return sz % entrySize == 0 && (uint64_t)off + sz <= size;
        };
        if ((header.relIntSize && !tableOk(header.relIntOffset, header.relIntSize, 12)) ||
            (header.relExtSize && !tableOk(header.relExtOffset, header.relExtSize, 12)) ||
            (header.expSymSize && !tableOk(header.expSymOffset, header.expSymSize, 16)) ||
            (header.impSymSize && !tableOk(header.impSymOffset, header.impSymSize, 12))) {
            error = "tabelle RSO fuori dal file";
            return false;
        }

        sectionFileOffsets.resize(header.numSections);
        sectionSizes.resize(header.numSections);
        for (uint32_t i = 0; i < header.numSections; ++i) {
            const uint8_t* e = data + header.sectionInfoOffset + i * 8u;
            sectionFileOffsets[i] = Be32(e + 0);
            sectionSizes[i] = Be32(e + 4);
            if (sectionSizes[i] != 0 && sectionFileOffsets[i] != 0 &&
                (uint64_t)sectionFileOffsets[i] + sectionSizes[i] > size) {
                error = "sezione RSO fuori dal file";
                return false;
            }
        }

        if (header.nameOffset != 0 && header.nameSize != 0 &&
            (uint64_t)header.nameOffset + header.nameSize <= size) {
            std::string embedded((const char*)data + header.nameOffset, header.nameSize);
            size_t zero = embedded.find('\0');
            if (zero != std::string::npos) embedded.resize(zero);
            if (!embedded.empty()) moduleName = embedded;
        }

        importSymbols = ReadSymbolNames(header.impSymOffset, header.impSymSize, 12, header.impSymNamesOffset);
        exportSymbols = ReadSymbolNames(header.expSymOffset, header.expSymSize, 16, header.expSymNamesOffset);
        return true;
    }

    std::unordered_map<std::string, uint32_t> GetExports() const {
        std::unordered_map<std::string, uint32_t> out;
        if (header.expSymSize == 0 || sectionAddresses.empty()) return out;
        for (uint32_t i = 0; i < exportSymbols.size(); ++i) {
            const uint8_t* e = rawBuffer.data() + header.expSymOffset + i * 16u;
            uint32_t symOff = Be32(e + 4);
            uint32_t secIdx = Be32(e + 8);
            if (secIdx < sectionAddresses.size() && sectionAddresses[secIdx] != 0)
                out[exportSymbols[i]] = sectionAddresses[secIdx] + symOff;
        }
        return out;
    }

    bool Apply(const RelMemoryView& memory, uint32_t loadAddress,
               const std::unordered_map<std::string, uint32_t>& resolver,
               uint32_t bssAddressIn = 0) {
        if (rawBuffer.empty()) {
            error = "nessun modulo RSO caricato";
            return false;
        }
        baseAddress = loadAddress;

        uint32_t maxEnd = 0;
        for (uint32_t i = 0; i < header.numSections; ++i)
            if (sectionFileOffsets[i] != 0)
                maxEnd = std::max(maxEnd, sectionFileOffsets[i] + sectionSizes[i]);
        bssAddress = bssAddressIn ? bssAddressIn : ((loadAddress + maxEnd + 31u) & ~31u);

        uint8_t* image = memory.Resolve(loadAddress, rawBuffer.size());
        if (!image) {
            error = "immagine RSO fuori dalla memoria guest";
            return false;
        }
        std::memcpy(image, rawBuffer.data(), rawBuffer.size());

        sectionAddresses.assign(header.numSections, 0);
        for (uint32_t i = 0; i < header.numSections; ++i) {
            if (sectionFileOffsets[i] == 0) sectionAddresses[i] = bssAddress;
            else sectionAddresses[i] = loadAddress + sectionFileOffsets[i];
        }
        if (header.bssSize != 0) {
            if (uint8_t* bss = memory.Resolve(bssAddress, header.bssSize))
                std::memset(bss, 0, header.bssSize);
        }

        if (!ApplyRelocTable(memory, header.relIntOffset, header.relIntSize, true, resolver)) return false;
        if (!ApplyRelocTable(memory, header.relExtOffset, header.relExtSize, false, resolver)) return false;

        prologAddress = header.prologSection ? SectionAddress(header.prologSection) + header.prologOffset : 0;
        epilogAddress = header.epilogSection ? SectionAddress(header.epilogSection) + header.epilogOffset : 0;
        unresolvedAddress = header.unresolvedSection
                                ? SectionAddress(header.unresolvedSection) + header.unresolvedOffset
                                : 0;
        return true;
    }

    uint32_t SectionAddress(uint32_t index) const {
        return index < sectionAddresses.size() ? sectionAddresses[index] : 0;
    }

private:
    std::vector<std::string> ReadSymbolNames(uint32_t off, uint32_t sz, uint32_t entrySize, uint32_t namesOff) const {
        std::vector<std::string> out;
        if (sz == 0) return out;
        for (uint32_t p = off; p + entrySize <= off + sz && p + entrySize <= rawBuffer.size(); p += entrySize) {
            uint32_t nameRel = Be32(rawBuffer.data() + p);
            std::string s;
            uint64_t noff = (uint64_t)namesOff + nameRel;
            if (noff < rawBuffer.size()) {
                const char* base = (const char*)rawBuffer.data() + noff;
                size_t maxLen = rawBuffer.size() - (size_t)noff;
                s.assign(base, strnlen(base, maxLen));
            }
            out.push_back(s);
        }
        return out;
    }

    bool ApplyRelocTable(const RelMemoryView& memory, uint32_t off, uint32_t sz, bool internal,
                         const std::unordered_map<std::string, uint32_t>& resolver) {
        if (sz == 0) return true;
        for (uint32_t p = off; p + 12 <= off + sz && p + 12 <= rawBuffer.size(); p += 12) {
            const uint8_t* e = rawBuffer.data() + p;
            uint32_t patchFileOff = Be32(e + 0);
            uint32_t symbolId = ((uint32_t)e[4] << 16) | ((uint32_t)e[5] << 8) | (uint32_t)e[6]; // u24 BE
            uint8_t type = e[7];
            uint32_t symbolOffset = Be32(e + 8);
            if (type == 0) continue;
            uint32_t symbolAddress = 0;
            if (internal) {
                if (symbolId >= header.numSections) {
                    error = "sezione simbolo RSO non valida";
                    return false;
                }
                symbolAddress = SectionAddress(symbolId) + symbolOffset;
            } else {
                if (symbolId >= importSymbols.size()) {
                    error = "indice import RSO non valido";
                    return false;
                }
                auto it = resolver.find(importSymbols[symbolId]);
                if (it == resolver.end()) {
                    ++skippedImports;
                    continue;
                }
                symbolAddress = it->second;
            }
            if (!ApplyOne(memory, baseAddress + patchFileOff, type, symbolAddress)) return false;
            ++relocationCount;
        }
        return true;
    }

    bool ApplyOne(const RelMemoryView& memory, uint32_t patchAddress, uint8_t type, uint32_t symbolAddress) {
        const size_t patchSize = (type >= 3 && type <= 6) ? 2u : 4u;
        uint8_t* patch = memory.Resolve(patchAddress, patchSize);
        if (!patch) {
            error = "destinazione rilocazione RSO fuori dalla memoria guest";
            return false;
        }
        uint32_t word = patchSize == 4 ? Be32(patch) : 0u;
        switch (type) {
            case 1: PutBe32(patch, symbolAddress); break;
            case 2: PutBe32(patch, (word & ~0x03FFFFFCu) | (symbolAddress & 0x03FFFFFCu)); break;
            case 3: case 4: PutBe16(patch, (uint16_t)(symbolAddress & 0xFFFFu)); break;
            case 5: PutBe16(patch, (uint16_t)((symbolAddress >> 16) & 0xFFFFu)); break;
            case 6: PutBe16(patch, (uint16_t)(((symbolAddress >> 16) + ((symbolAddress & 0x8000u) ? 1u : 0u)) & 0xFFFFu)); break;
            case 7: PutBe32(patch, (word & ~0xFFFCu) | (symbolAddress & 0xFFFCu)); break;
            case 8: PutBe32(patch, (word & ~0xFFFCu) | (symbolAddress & 0xFFFCu) | 0x00200000u); break;
            case 9: PutBe32(patch, ((word & ~0xFFFCu) | (symbolAddress & 0xFFFCu)) & ~0x00200000u); break;
            case 10: {
                int32_t delta = (int32_t)symbolAddress - (int32_t)patchAddress;
                PutBe32(patch, (word & ~0x03FFFFFCu) | ((uint32_t)delta & 0x03FFFFFCu));
                break;
            }
            case 11: {
                int32_t delta = (int32_t)symbolAddress - (int32_t)patchAddress;
                PutBe32(patch, (word & ~0xFFFCu) | ((uint32_t)delta & 0xFFFCu));
                break;
            }
            default: ++unknownRelocations; break;
        }
        return true;
    }
};

} // namespace WiiPort
