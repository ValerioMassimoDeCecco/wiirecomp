#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <fstream>
#include <iostream>
#include <cstring>
#include <cctype>
#include "wii_types.hpp"

namespace WiiPort {

#pragma pack(push, 1)
// Entry della File String Table (FST) della Wii
struct FSTEntryRaw {
    uint8_t  isDir;      // 0 = File, 1 = Directory
    uint8_t  nameOffsetHi;
    uint16_t nameOffsetLo;
    uint32_t fileOffset; // Se file: offset su disco (in blocchi da 4 byte). Se dir: parent index.
    uint32_t fileLength; // Se file: dimensione in byte. Se dir: next index non contenuto nella dir.
};
#pragma pack(pop)

struct VirtualFile {
    std::string path;
    uint64_t discOffset;
    uint32_t size;
    bool isDirectory;
};

// Parser del Filesystem Wii (FST / ISO / WBFS / Cartella estratta)
class WiiFileSystem {
public:
    std::unordered_map<std::string, VirtualFile> fileTable;
    std::string rootExtractedPath;
    bool isExtractedFolder = false;

    // Lettore dei byte dalla partizione DATA (offset relativi all'inizio partizione).
    std::function<bool(uint64_t offset, void* dst, uint32_t size)> discReader;

    void SetDiscReader(std::function<bool(uint64_t, void*, uint32_t)> reader) {
        discReader = std::move(reader);
    }

    static std::string NormalizePath(const std::string& path) {
        std::string out;
        out.reserve(path.size() + 1);
        bool lastSlash = false;
        for (char c : path) {
            if (c == '\\') c = '/';
            if (c == '/') {
                if (!lastSlash) out.push_back('/');
                lastSlash = true;
            } else {
                out.push_back(c);
                lastSlash = false;
            }
        }
        if (out.empty() || out.front() != '/') out.insert(out.begin(), '/');
        while (out.size() > 1 && out.back() == '/') out.pop_back();
        return out;
    }

    static std::string LowerPath(const std::string& path) {
        std::string out = path;
        for (char& c : out) c = (char)std::tolower((unsigned char)c);
        return out;
    }

    // Modalità 1: Inizializzazione da cartella estratta (es. dump con Wiimms ISO Tools)
    bool MountExtractedFolder(const std::string& folderPath) {
        rootExtractedPath = folderPath;
        isExtractedFolder = true;
        std::cout << "[VFS] Montata cartella risorse gioco: " << folderPath << "\n";
        return true;
    }

    // Modalità 2: Parsing della FST binaria dal dump ISO della Wii.
    // dataPartitionOffset e' l'offset della partizione DATA nel disco virtuale;
    // per /dev/di (ReadPartition) va passato 0.
    bool MountFromFST(const uint8_t* fstData, size_t fstSize, uint64_t dataPartitionOffset) {
        fileTable.clear();
        if (!fstData || fstSize < sizeof(FSTEntryRaw)) return false;

        const FSTEntryRaw* root = reinterpret_cast<const FSTEntryRaw*>(fstData);
        uint32_t totalEntries = WII_BYTESWAP32(root->fileLength);
        if (totalEntries < 2 || (uint64_t)totalEntries * sizeof(FSTEntryRaw) > fstSize) {
            return false;
        }
        const char* stringTable = reinterpret_cast<const char*>(fstData + (uint64_t)totalEntries * sizeof(FSTEntryRaw));
        size_t stringTableSize = fstSize - (uint64_t)totalEntries * sizeof(FSTEntryRaw);

        struct DirFrame {
            uint32_t endIndex;
            std::string path;
        };
        std::vector<DirFrame> stack;
        stack.push_back({ totalEntries, "" });

        for (uint32_t i = 1; i < totalEntries; ++i) {
            while (stack.size() > 1 && i >= stack.back().endIndex) stack.pop_back();

            const FSTEntryRaw* entry = reinterpret_cast<const FSTEntryRaw*>(fstData + (uint64_t)i * sizeof(FSTEntryRaw));
            uint32_t nameOffset = ((uint32_t)entry->nameOffsetHi << 16) | WII_BYTESWAP16(entry->nameOffsetLo);
            if (nameOffset >= stringTableSize) break;
            const char* rawName = stringTable + nameOffset;
            size_t maxName = stringTableSize - nameOffset;
            size_t nameLen = strnlen(rawName, maxName);
            if (nameLen == 0 || nameLen >= maxName) break;

            std::string fileName(rawName, nameLen);
            std::string parent = stack.back().path;
            std::string fullPath = parent + "/" + fileName;

            if (entry->isDir != 0) {
                uint32_t endIndex = WII_BYTESWAP32(entry->fileLength);
                if (endIndex <= i || endIndex > totalEntries) endIndex = totalEntries;
                stack.push_back({ endIndex, fullPath });
            } else {
                VirtualFile vf;
                vf.path = fullPath;
                vf.isDirectory = false;
                vf.size = WII_BYTESWAP32(entry->fileLength);
                vf.discOffset = dataPartitionOffset + ((uint64_t)WII_BYTESWAP32(entry->fileOffset) << 2);
                fileTable[fullPath] = vf;
            }
        }

        std::cout << "[VFS] FST montata con successo: " << fileTable.size() << " file indicizzati.\n";
        return true;
    }

    const VirtualFile* FindFile(const std::string& virtualPath) const {
        std::string normalized = NormalizePath(virtualPath);
        auto it = fileTable.find(normalized);
        if (it != fileTable.end()) return &it->second;

        // I nomi su disco possono avere case diverso da quello usato dal gioco.
        std::string lower = LowerPath(normalized);
        for (const auto& pair : fileTable) {
            if (LowerPath(pair.first) == lower) return &pair.second;
        }
        return nullptr;
    }

    // Lettura trasparente di un file di gioco per il driver /dev/di
    bool ReadFile(const std::string& virtualPath, std::vector<uint8_t>& outBuffer) {
        std::string normalized = NormalizePath(virtualPath);
        if (isExtractedFolder) {
            std::string realPath = rootExtractedPath;
            if (!realPath.empty() && realPath.back() == '/') realPath.pop_back();
            realPath += normalized;
            std::ifstream f(realPath, std::ios::binary);
            if (!f.is_open()) return false;

            f.seekg(0, std::ios::end);
            size_t size = (size_t)f.tellg();
            f.seekg(0, std::ios::beg);

            outBuffer.resize(size);
            f.read(reinterpret_cast<char*>(outBuffer.data()), (std::streamsize)size);
            return true;
        }

        const VirtualFile* vf = FindFile(normalized);
        if (!vf || vf->isDirectory) return false;
        if (!discReader) return false;

        outBuffer.resize(vf->size);
        if (vf->size == 0) return true;
        return discReader(vf->discOffset, outBuffer.data(), vf->size);
    }
};

} // namespace WiiPort
