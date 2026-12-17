#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <iostream>
#include "wii_types.hpp"
#include "wbfs_reader.hpp"

namespace WiiPort {

#pragma pack(push, 1)
struct DolHeaderRaw {
    uint32_t textOffset[7];
    uint32_t dataOffset[11];
    uint32_t textAddress[7];
    uint32_t dataAddress[11];
    uint32_t textSize[7];
    uint32_t dataSize[11];
    uint32_t bssAddress;
    uint32_t bssSize;
    uint32_t entryPoint;
    uint32_t unused[7];
};
#pragma pack(pop)

struct DolSection {
    uint32_t offset;
    uint32_t address;
    uint32_t size;
    bool isText;
    std::vector<uint8_t> data;
};

class DolExecutable {
public:
    uint32_t entryPoint = 0;
    uint32_t bssAddress = 0;
    uint32_t bssSize = 0;
    std::vector<DolSection> sections;

    bool Load(const std::string& filePath) {
        Log("[DOL] Caricamento file: " + filePath);
        if (DiscImageReader::IsDiscImage(filePath)) {
            Log("[DOL] Rilevata immagine disco WBFS/ISO: " + filePath);
            DiscImageReader disc;
            if (!disc.Open(filePath)) {
                std::cerr << "[DOL] Errore: impossibile aprire l'immagine disco " << filePath << std::endl;
                Log("[DOL] Errore: impossibile aprire l'immagine disco " + filePath);
                return false;
            }
            Log("[DOL] Estrazione main.dol dall'immagine disco...");
            std::vector<uint8_t> dolBytes;
            if (!disc.ExtractMainDol(dolBytes)) {
                std::cerr << "[DOL] Errore: impossibile estrarre main.dol da " << filePath << std::endl;
                Log("[DOL] Errore: impossibile estrarre main.dol da " + filePath);
                return false;
            }
            Log("[DOL] main.dol estratto: " + std::to_string(dolBytes.size()) + " byte");
            return LoadFromMemory(dolBytes.data(), dolBytes.size(), filePath + " [main.dol]");
        }

        std::ifstream file(filePath, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            std::cerr << "[DOL] Errore: impossibile aprire il file " << filePath << std::endl;
            Log("[DOL] Errore: impossibile aprire il file " + filePath);
            return false;
        }
        size_t fileSize = (size_t)file.tellg();
        Log("[DOL] File aperto: " + std::to_string(fileSize) + " byte");
        file.seekg(0, std::ios::beg);
        std::vector<uint8_t> bytes(fileSize);
        if (fileSize > 0) {
            file.read(reinterpret_cast<char*>(bytes.data()), fileSize);
        }
        return LoadFromMemory(bytes.data(), fileSize, filePath);
    }

    bool LoadFromMemory(const uint8_t* rawBytes, size_t fileSize, const std::string& filePath = "<memory>") {
        Log("[DOL] Parsing DOL da " + filePath + " (" + std::to_string(fileSize) + " byte)");
        if (!rawBytes || fileSize < sizeof(DolHeaderRaw)) {
            std::cerr << "[DOL] Errore: header corrotto o incompleto.\n";
            Log("[DOL] Errore: header corrotto o incompleto (dimensione " + std::to_string(fileSize) + ")");
            return false;
        }

        // Rifiuta esplicitamente file eseguibili Windows (MZ / PE)
        if (rawBytes[0] == 'M' && rawBytes[1] == 'Z') {
            std::cerr << "[DOL] Errore: il file selezionato e' un eseguibile Windows (.exe), non un file .dol per GameCube/Wii!\n";
            Log("[DOL] Errore: il file selezionato e' un eseguibile Windows (.exe), non un DOL");
            return false;
        }

        DolHeaderRaw rawHeader;
        std::memcpy(&rawHeader, rawBytes, sizeof(DolHeaderRaw));

        entryPoint = WII_BYTESWAP32(rawHeader.entryPoint);
        bssAddress = WII_BYTESWAP32(rawHeader.bssAddress);
        bssSize    = WII_BYTESWAP32(rawHeader.bssSize);
        {
            char hdrLog[256];
            snprintf(hdrLog, sizeof(hdrLog), "[DOL] Header: EntryPoint=0x%08X BSS=0x%08X size=0x%X (%u)",
                     entryPoint, bssAddress, bssSize, bssSize);
            Log(hdrLog);
        }

        // Verifica validita' dell'EntryPoint (deve risiedere nella memoria GameCube/Wii MEM1 o MEM2)
        bool epValid = (entryPoint >= 0x80000000 && entryPoint < 0x81800000) ||
                       (entryPoint >= 0x90000000 && entryPoint < 0x94000000);
        if (!epValid) {
            std::cerr << "[DOL] Errore: EntryPoint non valido (0x" << std::hex << entryPoint << "). Il file non e' un DOL valido.\n";
            Log("[DOL] Errore: EntryPoint non valido: " + HexStr(entryPoint));
            return false;
        }

        sections.clear();

        // 7 sezioni di codice (.text0 - .text6) e 11 di dati (.data0 - .data10)
        auto AddSection = [&](int index, uint32_t offset, uint32_t addr, uint32_t size, bool isText) {
            if (size == 0) return;
            const char* kind = isText ? "text" : "data";
            if (offset >= 0x100 && (uint64_t)offset + size <= fileSize) {
                DolSection sec;
                sec.offset = offset;
                sec.address = addr;
                sec.size = size;
                sec.isText = isText;
                sec.data.resize(size);
                std::memcpy(sec.data.data(), rawBytes + offset, size);
                sections.push_back(std::move(sec));
                char secLog[256];
                snprintf(secLog, sizeof(secLog), "[DOL] %s%d accettata: fileOffset=0x%X addr=0x%08X size=%u",
                         kind, index, offset, addr, size);
                Log(secLog);
            } else {
                char secLog[256];
                snprintf(secLog, sizeof(secLog), "[DOL] %s%d scartata: fileOffset=0x%X addr=0x%08X size=%u (fuori file %zu byte)",
                         kind, index, offset, addr, size, fileSize);
                Log(secLog);
            }
        };

        for (int i = 0; i < 7; ++i) {
            AddSection(i, WII_BYTESWAP32(rawHeader.textOffset[i]),
                       WII_BYTESWAP32(rawHeader.textAddress[i]),
                       WII_BYTESWAP32(rawHeader.textSize[i]), true);
        }
        for (int i = 0; i < 11; ++i) {
            AddSection(i, WII_BYTESWAP32(rawHeader.dataOffset[i]),
                       WII_BYTESWAP32(rawHeader.dataAddress[i]),
                       WII_BYTESWAP32(rawHeader.dataSize[i]), false);
        }

        if (sections.empty()) {
            std::cerr << "[DOL] Errore: nessuna sezione eseguibile valida trovata nel file.\n";
            Log("[DOL] Errore: nessuna sezione eseguibile valida trovata nel file");
            return false;
        }

        char logBuf[256];
        snprintf(logBuf, sizeof(logBuf), "[DOL] Caricato (%s): %zu sezioni, EntryPoint: 0x%08X", filePath.c_str(), sections.size(), entryPoint);
        Log(logBuf);
        return true;
    }

    bool ContainsAsciiTag(const char* tag) const {
        if (!tag || !*tag) return false;
        size_t len = std::strlen(tag);
        for (const auto& sec : sections) {
            if (sec.data.size() < len) continue;
            auto it = std::search(sec.data.begin(), sec.data.end(), tag, tag + len);
            if (it != sec.data.end()) return true;
        }
        return false;
    }

    // Verifica se un indirizzo ricade in una sezione di codice eseguibile
    bool IsCodeAddress(uint32_t addr) const {
        for (const auto& sec : sections) {
            if (sec.isText && addr >= sec.address && addr < (sec.address + sec.size)) {
                return true;
            }
        }
        return false;
    }

    // Legge una parola a 32-bit (istruzione PowerPC) dall'indirizzo specificato
    bool ReadInstruction(uint32_t addr, uint32_t& outInstr) const {
        for (const auto& sec : sections) {
            if (sec.isText && addr >= sec.address && addr < (sec.address + sec.size)) {
                uint32_t offset = addr - sec.address;
                if (offset + 4 <= sec.size) {
                    uint32_t raw;
                    std::memcpy(&raw, &sec.data[offset], 4);
                    outInstr = WII_BYTESWAP32(raw); // Broadway memorizza le istruzioni big-endian
                    return true;
                }
            }
        }
        return false;
    }
};

} // namespace WiiPort
