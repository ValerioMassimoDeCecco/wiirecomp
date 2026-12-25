#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <openssl/evp.h>
#endif
#include <cstdint>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include <unordered_map>
#include <deque>
#include <mutex>
#include <algorithm>
#include <iostream>
#include "wii_types.hpp"

#ifdef _WIN32
#pragma comment(lib, "bcrypt.lib")
#endif

namespace WiiPort {

/// Lettore completo e thread-safe per immagini disco Nintendo Wii (.wbfs e .iso),
/// con decrittazione AES-128-CBC delle partizioni DATA tramite Windows CNG (bcrypt.dll).
class DiscImageReader {
public:
    static constexpr uint64_t CLUSTER_PHYS_SIZE = 0x8000ULL; // 32 KB fisici
    static constexpr uint64_t CLUSTER_DATA_SIZE = 0x7C00ULL; // 31 KB payload (dopo 0x400 byte hash H0)
    static constexpr uint64_t CLUSTER_HASH_SIZE = 0x400ULL;
    static constexpr size_t   MAX_CACHED_CLUSTERS = 128;     // ~4 MB cache LRU

    struct DiscHeaderInfo {
        std::string gameId;
        std::string gameTitle;
        bool isWii = false;
    };

    bool isOpen = false;
    bool isWbfs = false;
    bool isWiiDisc = false;
    bool isPartitionEncrypted = false;
    std::string imagePath;

    // Geometria WBFS
    uint32_t nHdSec = 0;
    uint64_t hdSecSz = 512;
    uint64_t wbfsSecSz = 0x200000ULL;
    std::vector<uint16_t> wlbaTable;

    // Metadati disco e partizione DATA
    std::string gameId;
    std::string gameTitle;
    uint8_t regionByte = 2; // 0=JAP, 1=USA, 2=EUR, 4=KOR
    uint64_t dataPartOffset = 0;      // offset della partizione nel disco virtuale
    uint64_t dataPartDataOffset = 0;  // offset dei cluster dati nella partizione (tipicamente 0x20000)
    uint64_t dataPartDataSize = 0;
    uint8_t titleKey[16] = {};

    // Header boot, BI2, DOL, FST
    uint32_t dolOffsetInPart = 0;
    uint32_t fstOffsetInPart = 0;
    uint32_t fstSize = 0;
    std::vector<uint8_t> bootAndBi2; // 0x2440 byte
    std::vector<uint8_t> fstData;

private:
#ifdef _WIN32
    HANDLE fileHandle = INVALID_HANDLE_VALUE;
    BCRYPT_ALG_HANDLE aesAlg = nullptr;
    BCRYPT_KEY_HANDLE aesKey = nullptr;
#else
    int fileHandle = -1;
    EVP_CIPHER_CTX* aesCtx = nullptr;
#endif
    bool deviceFile = false;
    mutable std::mutex ioMutex;

    // Cache cluster decifrati (indice cluster -> 0x7C00 byte)
    mutable std::unordered_map<uint64_t, std::vector<uint8_t>> clusterCache;
    mutable std::deque<uint64_t> clusterLru;

    static inline uint32_t ReadBE32(const uint8_t* p) {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    }

    static inline uint16_t ReadBE16(const uint8_t* p) {
        return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
    }

    bool RawFileRead(uint64_t offset, void* dst, uint32_t size) const {
#ifdef _WIN32
        if (fileHandle == INVALID_HANDLE_VALUE) return false;
        if (deviceFile) return RawSectorRead(fileHandle, offset, dst, size);
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)offset;
        if (!SetFilePointerEx(fileHandle, li, nullptr, FILE_BEGIN)) return false;

        uint8_t* out = reinterpret_cast<uint8_t*>(dst);
        uint32_t totalRead = 0;
        while (totalRead < size) {
            DWORD chunk = (size - totalRead > 0x10000000u) ? 0x10000000u : (DWORD)(size - totalRead);
            DWORD got = 0;
            if (!::ReadFile(fileHandle, out + totalRead, chunk, &got, nullptr) || got == 0) {
                return false;
            }
            totalRead += (uint32_t)got;
        }
        return true;
#else
        if (fileHandle < 0) return false;
        if (deviceFile) return RawSectorRead(fileHandle, offset, dst, size);
        uint8_t* out = reinterpret_cast<uint8_t*>(dst);
        uint32_t totalRead = 0;
        while (totalRead < size) {
            const ssize_t got = pread(fileHandle, out + totalRead, size - totalRead, (off_t)(offset + totalRead));
            if (got <= 0) {
                if (got < 0 && errno == EINTR) continue;
                return false;
            }
            totalRead += (uint32_t)got;
        }
        return true;
#endif
    }

    static bool AesCbcDecryptOneShot(const uint8_t key[16], const uint8_t ivIn[16], const uint8_t* src, uint8_t* dst, uint32_t len) {
#ifdef _WIN32
        BCRYPT_ALG_HANDLE hAlg = nullptr;
        BCRYPT_KEY_HANDLE hKey = nullptr;
        if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
        bool ok = false;
        const wchar_t mode[] = BCRYPT_CHAIN_MODE_CBC;
        if (BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, (PUCHAR)mode, sizeof(mode), 0) == 0 &&
            BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, const_cast<PUCHAR>(key), 16, 0) == 0) {
            uint8_t iv[16];
            std::memcpy(iv, ivIn, 16);
            ULONG outLen = 0;
            ok = (BCryptDecrypt(hKey, const_cast<PUCHAR>(src), len, nullptr, iv, 16, dst, len, &outLen, 0) == 0);
            BCryptDestroyKey(hKey);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return ok;
#else
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        if (!ctx) return false;
        bool ok = false;
        if (EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key, ivIn) == 1 &&
            EVP_CIPHER_CTX_set_padding(ctx, 0) == 1) {
            int outLen = 0, finalLen = 0;
            ok = EVP_DecryptUpdate(ctx, dst, &outLen, src, (int)len) == 1 &&
                 EVP_DecryptFinal_ex(ctx, dst + outLen, &finalLen) == 1 &&
                 (uint32_t)(outLen + finalLen) == len;
        }
        EVP_CIPHER_CTX_free(ctx);
        return ok;
#endif
    }

    bool InitPersistentAesKey(const uint8_t key[16]) {
#ifdef _WIN32
        if (aesKey) { BCryptDestroyKey(aesKey); aesKey = nullptr; }
        if (aesAlg) { BCryptCloseAlgorithmProvider(aesAlg, 0); aesAlg = nullptr; }
        if (BCryptOpenAlgorithmProvider(&aesAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
        const wchar_t mode[] = BCRYPT_CHAIN_MODE_CBC;
        if (BCryptSetProperty(aesAlg, BCRYPT_CHAINING_MODE, (PUCHAR)mode, sizeof(mode), 0) != 0) return false;
        if (BCryptGenerateSymmetricKey(aesAlg, &aesKey, nullptr, 0, const_cast<PUCHAR>(key), 16, 0) != 0) return false;
        return true;
#else
        if (aesCtx) { EVP_CIPHER_CTX_free(aesCtx); aesCtx = nullptr; }
        aesCtx = EVP_CIPHER_CTX_new();
        if (!aesCtx) return false;
        if (EVP_DecryptInit_ex(aesCtx, EVP_aes_128_cbc(), nullptr, key, nullptr) != 1 ||
            EVP_CIPHER_CTX_set_padding(aesCtx, 0) != 1) {
            EVP_CIPHER_CTX_free(aesCtx);
            aesCtx = nullptr;
            return false;
        }
        return true;
#endif
    }

    bool ReadDiscInternal(uint64_t discOffset, void* dst, uint32_t size) const {
        if (!isWbfs) {
            return RawFileRead(discOffset, dst, size);
        }
        uint8_t* out = reinterpret_cast<uint8_t*>(dst);
        uint32_t done = 0;
        while (done < size) {
            uint64_t cur = discOffset + done;
            uint64_t secIdx = cur / wbfsSecSz;
            uint64_t secOff = cur % wbfsSecSz;
            uint32_t chunk = (uint32_t)std::min<uint64_t>((uint64_t)(size - done), wbfsSecSz - secOff);
            if (secIdx >= wlbaTable.size() || wlbaTable[(size_t)secIdx] == 0) {
                std::memset(out + done, 0, chunk);
            } else {
                uint64_t physOff = (uint64_t)wlbaTable[(size_t)secIdx] * wbfsSecSz + secOff;
                if (!RawFileRead(physOff, out + done, chunk)) {
                    std::memset(out + done, 0, chunk);
                }
            }
            done += chunk;
        }
        return true;
    }

    const std::vector<uint8_t>* GetDecryptedClusterLocked(uint64_t clusterIdx) const {
        auto it = clusterCache.find(clusterIdx);
        if (it != clusterCache.end()) {
            return &it->second;
        }

        std::vector<uint8_t> raw(CLUSTER_PHYS_SIZE, 0);
        uint64_t physClusterOff = dataPartOffset + dataPartDataOffset + clusterIdx * CLUSTER_PHYS_SIZE;
        if (!ReadDiscInternal(physClusterOff, raw.data(), (uint32_t)CLUSTER_PHYS_SIZE)) {
            return nullptr;
        }

        std::vector<uint8_t> dec(CLUSTER_DATA_SIZE, 0);
#ifdef _WIN32
        if (isPartitionEncrypted && aesKey) {
            uint8_t iv[16];
            std::memcpy(iv, raw.data() + 0x3D0, 16);
            ULONG outLen = 0;
            if (BCryptDecrypt(aesKey, raw.data() + CLUSTER_HASH_SIZE, (ULONG)CLUSTER_DATA_SIZE,
                              nullptr, iv, 16, dec.data(), (ULONG)CLUSTER_DATA_SIZE, &outLen, 0) != 0) {
                return nullptr;
            }
        } else {
#else
        if (isPartitionEncrypted && aesCtx) {
            const uint8_t* iv = raw.data() + 0x3D0;
            int outLen = 0, finalLen = 0;
            if (EVP_DecryptInit_ex(aesCtx, nullptr, nullptr, nullptr, iv) != 1 ||
                EVP_DecryptUpdate(aesCtx, dec.data(), &outLen, raw.data() + CLUSTER_HASH_SIZE, (int)CLUSTER_DATA_SIZE) != 1 ||
                EVP_DecryptFinal_ex(aesCtx, dec.data() + outLen, &finalLen) != 1 ||
                (uint32_t)(outLen + finalLen) != CLUSTER_DATA_SIZE) {
                return nullptr;
            }
        } else {
#endif
            std::memcpy(dec.data(), raw.data() + CLUSTER_HASH_SIZE, (size_t)CLUSTER_DATA_SIZE);
        }

        if (clusterCache.size() >= MAX_CACHED_CLUSTERS && !clusterLru.empty()) {
            uint64_t evict = clusterLru.front();
            clusterLru.pop_front();
            clusterCache.erase(evict);
        }
        clusterLru.push_back(clusterIdx);
        auto [insIt, _] = clusterCache.emplace(clusterIdx, std::move(dec));
        return &insIt->second;
    }

public:
    DiscImageReader() = default;
    ~DiscImageReader() { Close(); }

    static bool IsDevicePath(const std::string& path) {
#ifdef _WIN32
        if (path.size() > 4 && path.compare(0, 4, "\\\\.\\") == 0) return true;
        const bool driveRoot = (path.size() == 2 || (path.size() == 3 && (path[2] == '\\' || path[2] == '/')));
        return driveRoot && path[1] == ':' && std::isalpha((unsigned char)path[0]);
#else
        return path.rfind("/dev/", 0) == 0;
#endif
    }

    static std::string NormalizePath(const std::string& path) {
#ifdef _WIN32
        const bool driveRoot = (path.size() == 2 || (path.size() == 3 && (path[2] == '\\' || path[2] == '/')));
        if (driveRoot && path[1] == ':' && std::isalpha((unsigned char)path[0])) {
            return std::string("\\\\.\\") + path.substr(0, 2);
        }
#endif
        return path;
    }

    // Lettori ottici fisici e unita' ISO virtuali leggono a settori da 2048 byte.
#ifdef _WIN32
    static bool RawSectorRead(HANDLE h, uint64_t offset, void* dst, uint32_t size) {
        if (h == INVALID_HANDLE_VALUE) return false;
#else
    static bool RawSectorRead(int h, uint64_t offset, void* dst, uint32_t size) {
        if (h < 0) return false;
#endif
        const uint64_t mask = 2047ULL;
        const uint64_t alignedOff = offset & ~mask;
        const uint32_t lead = (uint32_t)(offset - alignedOff);
        const uint64_t alignedSize = (lead + (uint64_t)size + mask) & ~mask;
#ifdef _WIN32
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)alignedOff;
        if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) return false;

        uint8_t* out = reinterpret_cast<uint8_t*>(dst);
        if (alignedOff == offset && alignedSize == size) {
            uint32_t total = 0;
            while (total < size) {
                DWORD want = (DWORD)std::min<uint64_t>(size - total, 0x10000000u);
                DWORD got = 0;
                if (!::ReadFile(h, out + total, want, &got, nullptr) || got == 0) return false;
                total += got;
            }
            return true;
        }
        std::vector<uint8_t> buf((size_t)alignedSize);
        uint32_t total = 0;
        while (total < alignedSize) {
            DWORD want = (DWORD)std::min<uint64_t>(alignedSize - total, 0x10000000u);
            DWORD got = 0;
            if (!::ReadFile(h, buf.data() + total, want, &got, nullptr) || got == 0) return false;
            total += got;
        }
        std::memcpy(dst, buf.data() + lead, size);
        return true;
#else
        auto ReadAt = [&](uint64_t off, uint8_t* out, uint64_t len) -> bool {
            uint64_t total = 0;
            while (total < len) {
                const ssize_t got = pread(h, out + total, (size_t)(len - total), (off_t)(off + total));
                if (got <= 0) {
                    if (got < 0 && errno == EINTR) continue;
                    return false;
                }
                total += (uint64_t)got;
            }
            return true;
        };
        if (alignedOff == offset && alignedSize == size) {
            return ReadAt(alignedOff, reinterpret_cast<uint8_t*>(dst), size);
        }
        std::vector<uint8_t> buf((size_t)alignedSize);
        if (!ReadAt(alignedOff, buf.data(), alignedSize)) return false;
        std::memcpy(dst, buf.data() + lead, size);
        return true;
#endif
    }

    static bool IsDiscImage(const std::string& path) {
        std::string low = path;
        std::transform(low.begin(), low.end(), low.begin(), ::tolower);
        if (low.size() >= 5 && low.substr(low.size() - 5) == ".wbfs") return true;
        if (low.size() >= 4 && low.substr(low.size() - 4) == ".iso")  return true;

        const bool device = IsDevicePath(path);
        const std::string openPath = NormalizePath(path);
#ifdef _WIN32
        HANDLE h = CreateFileA(openPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        uint8_t hdr[0x24] = {};
        bool ok = false;
        if (device) {
            ok = RawSectorRead(h, 0, hdr, sizeof(hdr));
        } else {
            DWORD got = 0;
            ok = ::ReadFile(h, hdr, sizeof(hdr), &got, nullptr) && got >= 0x20;
        }
        CloseHandle(h);
#else
        const int h = ::open(openPath.c_str(), O_RDONLY | O_CLOEXEC);
        if (h < 0) return false;
        uint8_t hdr[0x24] = {};
        bool ok = false;
        if (device) {
            ok = RawSectorRead(h, 0, hdr, sizeof(hdr));
        } else {
            ok = pread(h, hdr, sizeof(hdr), 0) >= 0x20;
        }
        ::close(h);
#endif
        if (!ok) return false;
        if (std::memcmp(hdr, "WBFS", 4) == 0) return true;
        if (ReadBE32(hdr + 0x18) == 0x5D1C9EA3u || ReadBE32(hdr + 0x1C) == 0xC2339F3Du) return true;
        return false;
    }

    // Legge solo l'header grezzo (senza decifrare partizioni) per mostrare ID/titolo.
    static bool ReadRawDiscHeader(const std::string& path, DiscHeaderInfo& info) {
        info = {};
        const bool device = IsDevicePath(path);
        const std::string openPath = NormalizePath(path);
#ifdef _WIN32
        HANDLE h = CreateFileA(openPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, device ? FILE_FLAG_RANDOM_ACCESS : FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        uint8_t hdr[0x100] = {};
        bool ok = false;
        if (device) {
            ok = RawSectorRead(h, 0, hdr, sizeof(hdr));
        } else {
            DWORD got = 0;
            ok = ::ReadFile(h, hdr, sizeof(hdr), &got, nullptr) && got >= sizeof(hdr);
        }
        CloseHandle(h);
#else
        const int h = ::open(openPath.c_str(), O_RDONLY | O_CLOEXEC);
        if (h < 0) return false;
        uint8_t hdr[0x100] = {};
        bool ok = false;
        if (device) {
            ok = RawSectorRead(h, 0, hdr, sizeof(hdr));
        } else {
            ok = pread(h, hdr, sizeof(hdr), 0) >= (ssize_t)sizeof(hdr);
        }
        ::close(h);
#endif
        if (!ok) return false;
        const uint32_t wiiMagic = ReadBE32(hdr + 0x18);
        const uint32_t gcMagic = ReadBE32(hdr + 0x1C);
        if (wiiMagic != 0x5D1C9EA3u && gcMagic != 0xC2339F3Du) return false;
        info.isWii = (wiiMagic == 0x5D1C9EA3u);
        info.gameId.assign(reinterpret_cast<const char*>(hdr), 6);
        const char* titlePtr = reinterpret_cast<const char*>(hdr + 0x20);
        info.gameTitle.assign(titlePtr, strnlen(titlePtr, 64));
        return true;
    }

    // Cerca un disco Wii/GameCube inserito in un lettore ottico fisico o virtuale.
    static std::string FindOpticalDiscDrive() {
#ifdef _WIN32
        wchar_t drives[512] = {};
        const DWORD len = GetLogicalDriveStringsW(511, drives);
        if (len == 0) return {};
        for (const wchar_t* d = drives; *d; d += wcslen(d) + 1) {
            if (GetDriveTypeW(d) != DRIVE_CDROM) continue;
            std::string dev = "\\\\.\\";
            dev.push_back((char)d[0]);
            dev.push_back(':');
            if (IsDiscImage(dev)) return dev;
        }
        return {};
#else
        for (int i = 0; i < 8; ++i) {
            std::string dev = "/dev/sr" + std::to_string(i);
            if (access(dev.c_str(), R_OK) == 0 && IsDiscImage(dev)) return dev;
        }
        for (const char* dev : {"/dev/cdrom", "/dev/dvd"}) {
            if (access(dev, R_OK) == 0 && IsDiscImage(dev)) return dev;
        }
        return {};
#endif
    }

    void Close() {
        std::lock_guard<std::mutex> lock(ioMutex);
        isOpen = false;
        isWbfs = false;
        isWiiDisc = false;
        isPartitionEncrypted = false;
        deviceFile = false;
        wlbaTable.clear();
        clusterCache.clear();
        clusterLru.clear();
        bootAndBi2.clear();
        fstData.clear();
#ifdef _WIN32
        if (aesKey) { BCryptDestroyKey(aesKey); aesKey = nullptr; }
        if (aesAlg) { BCryptCloseAlgorithmProvider(aesAlg, 0); aesAlg = nullptr; }
        if (fileHandle != INVALID_HANDLE_VALUE) { CloseHandle(fileHandle); fileHandle = INVALID_HANDLE_VALUE; }
#else
        if (aesCtx) { EVP_CIPHER_CTX_free(aesCtx); aesCtx = nullptr; }
        if (fileHandle >= 0) { ::close(fileHandle); fileHandle = -1; }
#endif
    }

    bool Open(const std::string& path) {
        Close();
        std::lock_guard<std::mutex> lock(ioMutex);

        deviceFile = IsDevicePath(path);
        const std::string openPath = NormalizePath(path);
#ifdef _WIN32
        HANDLE h = CreateFileA(openPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
#else
        const int h = ::open(openPath.c_str(), O_RDONLY | O_CLOEXEC);
        if (h < 0) {
#endif
            std::cerr << "[DISC] Impossibile aprire immagine disco: " << path << "\n";
            Log("[DISC] Impossibile aprire immagine disco: " + path);
            deviceFile = false;
            return false;
        }
        fileHandle = h;
        imagePath = openPath;
        Log("[DISC] Aperto file immagine: " + openPath);

        uint8_t hdr[512] = {};
        if (!RawFileRead(0, hdr, 512)) {
            Log("[DISC] Errore lettura header (512 byte) da " + path);
            Close();
            return false;
        }

        if (std::memcmp(hdr, "WBFS", 4) == 0) {
            isWbfs = true;
            nHdSec = ReadBE32(hdr + 4);
            hdSecSz = 1ULL << hdr[8];
            wbfsSecSz = 1ULL << hdr[9];
            Log("[DISC] Formato WBFS: nHdSec=" + std::to_string(nHdSec) +
                " hdSecSz=" + std::to_string(hdSecSz) + " wbfsSecSz=" + std::to_string(wbfsSecSz));
            if (hdSecSz < 512 || wbfsSecSz < 0x8000ULL) {
                Log("[DISC] Geometria WBFS non valida");
                Close(); return false;
            }

            // Slot 0 attivo: cerchiamo il primo slot != 0 nella disc table a 0x0C
            int activeSlot = -1;
            for (int i = 0; i < 500 && (12 + i) < 512; ++i) {
                if (hdr[12 + i] != 0) { activeSlot = i; break; }
            }
            if (activeSlot < 0) {
                Log("[DISC] Nessuno slot WBFS attivo nella disc table");
                Close(); return false;
            }
            Log("[DISC] Slot WBFS attivo: " + std::to_string(activeSlot));

            // Numero di settori WBFS per disco DL Wii (~8.7 GB = 143432*2 settori da 32KB)
            uint64_t nWbfsPerDisc = (143432ULL * 2ULL * 0x8000ULL) / wbfsSecSz;
            if (nWbfsPerDisc < 2300) nWbfsPerDisc = 4608;
            uint64_t discInfoSize = ((0x100ULL + nWbfsPerDisc * 2ULL + hdSecSz - 1ULL) / hdSecSz) * hdSecSz;
            uint64_t slotOffset = hdSecSz + (uint64_t)activeSlot * discInfoSize;

            std::vector<uint8_t> slotBuf(0x100 + nWbfsPerDisc * 2ULL, 0);
            if (!RawFileRead(slotOffset, slotBuf.data(), (uint32_t)slotBuf.size())) {
                // Fallback su file più piccoli (es. header SL corto)
                slotBuf.assign(0x100 + 4608 * 2, 0);
                if (!RawFileRead(slotOffset, slotBuf.data(), (uint32_t)slotBuf.size())) {
                    Log("[DISC] Errore lettura tabella WLBA WBFS");
                    Close(); return false;
                }
            }

            wlbaTable.resize((slotBuf.size() - 0x100) / 2);
            for (size_t i = 0; i < wlbaTable.size(); ++i) {
                wlbaTable[i] = ReadBE16(slotBuf.data() + 0x100 + i * 2);
            }
            Log("[DISC] Tabella WBFS letta: " + std::to_string(wlbaTable.size()) + " settori");
        } else {
            isWbfs = false;
            Log("[DISC] Formato ISO raw (nessun header WBFS)");
        }

        // Lettura disc header (virtual offset 0)
        uint8_t discHdr[0x100] = {};
        if (!ReadDiscInternal(0, discHdr, sizeof(discHdr))) {
            Log("[DISC] Errore lettura disc header");
            Close(); return false;
        }

        gameId = std::string(reinterpret_cast<const char*>(discHdr), 6);
        const char* titlePtr = reinterpret_cast<const char*>(discHdr + 0x20);
        gameTitle = std::string(titlePtr, strnlen(titlePtr, 64));
        regionByte = (uint8_t)((gameId.size() >= 4 && gameId[3] == 'E') ? 1 : (gameId.size() >= 4 && gameId[3] == 'J') ? 0 : (gameId.size() >= 4 && gameId[3] == 'K') ? 4 : 2);
        Log("[DISC] Disc header: id=" + gameId + " titolo=\"" + gameTitle + "\" regione=" + std::to_string((int)regionByte));

        uint32_t wiiMagic = ReadBE32(discHdr + 0x18);
        uint32_t gcMagic  = ReadBE32(discHdr + 0x1C);
        isWiiDisc = (wiiMagic == 0x5D1C9EA3u);
        Log(std::string("[DISC] Piattaforma rilevata: ") + (isWiiDisc ? "Wii" : "GameCube"));

        if (!isWiiDisc && gcMagic != 0xC2339F3Du) {
            std::cerr << "[DISC] Magic disco non riconosciuto (" << gameId << ").\n";
            Log("[DISC] Magic disco non riconosciuto (" + gameId + ")");
            Close();
            return false;
        }

        if (isWiiDisc) {
            // Cerca la partizione DATA (tipo 0) nella partition table @ 0x40000
            Log("[DISC] Lettura partition table Wii @ 0x40000...");
            uint8_t ptbl[32] = {};
            if (!ReadDiscInternal(0x40000ULL, ptbl, sizeof(ptbl))) {
                Log("[DISC] Errore lettura partition table");
                Close(); return false;
            }
            bool foundDataPart = false;
            for (int t = 0; t < 4 && !foundDataPart; ++t) {
                uint32_t cnt = ReadBE32(ptbl + t * 8);
                uint32_t tblOff4 = ReadBE32(ptbl + t * 8 + 4);
                if (cnt > 0 && cnt < 64 && tblOff4 > 0) {
                    std::vector<uint8_t> entries(cnt * 8);
                    if (ReadDiscInternal((uint64_t)tblOff4 << 2, entries.data(), (uint32_t)entries.size())) {
                        for (uint32_t j = 0; j < cnt; ++j) {
                            uint32_t pOff4 = ReadBE32(entries.data() + j * 8);
                            uint32_t pType = ReadBE32(entries.data() + j * 8 + 4);
                            if (pType == 0) {
                                dataPartOffset = (uint64_t)pOff4 << 2;
                                foundDataPart = true;
                                Log("[DISC] Partizione DATA trovata a offset 0x" + std::to_string(dataPartOffset));
                                break;
                            }
                        }
                    }
                }
            }
            if (!foundDataPart) {
                Log("[DISC] Partizione DATA non trovata");
                Close(); return false;
            }

            // Ticket & TMD offsets all'inizio della partizione
            Log("[DISC] Lettura ticket partizione DATA...");
            uint8_t tik[0x2C0] = {};
            if (!ReadDiscInternal(dataPartOffset, tik, sizeof(tik))) {
                Log("[DISC] Errore lettura ticket partizione");
                Close(); return false;
            }
            dataPartDataOffset = (uint64_t)ReadBE32(tik + 0x2B8) << 2;
            dataPartDataSize   = (uint64_t)ReadBE32(tik + 0x2BC) << 2;
            Log("[DISC] Data offset=0x" + std::to_string(dataPartDataOffset) + " size=0x" + std::to_string(dataPartDataSize));

            static const uint8_t kWiiCommonKey[16]   = { 0xEB,0xE4,0x2A,0x22,0x5E,0x85,0x93,0xE4,0x48,0xD9,0xC5,0x45,0x73,0x81,0xAA,0xF7 };
            static const uint8_t kKoreanCommonKey[16]= { 0x63,0xB8,0x2B,0xB4,0xF4,0x61,0x4E,0x2E,0x13,0xF2,0xFE,0xFB,0xBA,0x4C,0x9B,0x7E };
            const uint8_t* commonKey = (tik[0x1F1] == 1) ? kKoreanCommonKey : kWiiCommonKey;

            uint8_t iv[16] = {};
            std::memcpy(iv, tik + 0x1DC, 8);
            if (!AesCbcDecryptOneShot(commonKey, iv, tik + 0x1BF, titleKey, 16)) {
                Log("[DISC] Decrittazione title key fallita");
                Close(); return false;
            }
            Log("[DISC] Title key decifrata");

            // Verifica se il cluster 0 e' cifrato o in chiaro (scrubbed/unencrypted)
            uint8_t cl0[CLUSTER_PHYS_SIZE] = {};
            if (!ReadDiscInternal(dataPartOffset + dataPartDataOffset, cl0, (uint32_t)CLUSTER_PHYS_SIZE)) {
                Log("[DISC] Errore lettura cluster 0");
                Close(); return false;
            }
            if (ReadBE32(cl0 + CLUSTER_HASH_SIZE + 0x18) == 0x5D1C9EA3u) {
                isPartitionEncrypted = false;
                Log("[DISC] Partizione DATA in chiaro (non cifrata)");
            } else {
                isPartitionEncrypted = true;
                Log("[DISC] Partizione DATA cifrata: inizializzo chiave AES persistente...");
                if (!InitPersistentAesKey(titleKey)) {
                    Log("[DISC] InitPersistentAesKey fallita");
                    Close(); return false;
                }
            }
        } else {
            // GameCube ISO: non cifrato, nessun offset partizione
            isPartitionEncrypted = false;
            dataPartOffset = 0;
            dataPartDataOffset = 0;
            dataPartDataSize = 1459978240ULL;
            Log("[DISC] GameCube ISO: nessuna partizione cifrata");
        }

        // Leggi boot.bin + bi2.bin (0x2440 byte) dalla partizione decifrata
        bootAndBi2.resize(0x2440);
        isOpen = true;
        // Bypassiamo il lock esterno usando lettura cluster/diretta interna
        auto ReadPartInternal = [&](uint64_t relOff, uint8_t* dst, uint32_t sz) -> bool {
            uint32_t done = 0;
            while (done < sz) {
                if (!isWiiDisc) {
                    if (!ReadDiscInternal(relOff + done, dst + done, sz - done)) return false;
                    done = sz;
                    break;
                }
                uint64_t cur = relOff + done;
                uint64_t blk = cur / CLUSTER_DATA_SIZE;
                uint64_t boff = cur % CLUSTER_DATA_SIZE;
                uint32_t chunk = (uint32_t)std::min<uint64_t>((uint64_t)(sz - done), CLUSTER_DATA_SIZE - boff);
                const auto* cl = GetDecryptedClusterLocked(blk);
                if (!cl) return false;
                std::memcpy(dst + done, cl->data() + boff, chunk);
                done += chunk;
            }
            return true;
        };

        if (!ReadPartInternal(0, bootAndBi2.data(), 0x2440)) { Close(); return false; }
        if (isWiiDisc && ReadBE32(bootAndBi2.data() + 0x18) != 0x5D1C9EA3u) {
            std::cerr << "[DISC] Decrittazione partizione Wii fallita (magic invalido).\n";
            Close();
            return false;
        }

        uint32_t shift = isWiiDisc ? 2u : 0u;
        dolOffsetInPart = ReadBE32(bootAndBi2.data() + 0x420) << shift;
        fstOffsetInPart = ReadBE32(bootAndBi2.data() + 0x424) << shift;
        fstSize         = ReadBE32(bootAndBi2.data() + 0x428) << shift;

        if (fstOffsetInPart > 0 && fstSize > 0 && fstSize <= 16 * 1024 * 1024) {
            fstData.resize(fstSize);
            if (!ReadPartInternal(fstOffsetInPart, fstData.data(), fstSize)) {
                fstData.clear();
            }
        }

        std::cout << "[DISC] Montato disco " << (isWbfs ? "WBFS" : "ISO") << ": " << gameId
                  << " '" << gameTitle << "' (DOL @ 0x" << std::hex << dolOffsetInPart
                  << ", FST @ 0x" << fstOffsetInPart << ", sz 0x" << fstSize << std::dec << ")\n";
        {
            char dlog[384];
            snprintf(dlog, sizeof(dlog), "[DISC] Montato disco %s: %s \"%s\" (DOL @ 0x%llX, FST @ 0x%X, sz 0x%X, boot+bi2=%zu, fst=%zu)",
                     isWbfs ? "WBFS" : "ISO", gameId.c_str(), gameTitle.c_str(),
                     (unsigned long long)dolOffsetInPart, fstOffsetInPart, fstSize,
                     bootAndBi2.size(), fstData.size());
            Log(dlog);
        }
        return true;
    }

    bool ReadDisc(uint64_t discOffset, void* dst, uint32_t size) const {
        std::lock_guard<std::mutex> lock(ioMutex);
        if (!isOpen) return false;
        return ReadDiscInternal(discOffset, dst, size);
    }

    /// Legge byte decifrati dalla partizione DATA partendo da `relOffset` (usato da /dev/di e DVDRead).
    bool ReadPartition(uint64_t relOffset, void* dst, uint32_t size) const {
        std::lock_guard<std::mutex> lock(ioMutex);
        if (!isOpen) return false;
        if (!isWiiDisc) {
            return ReadDiscInternal(relOffset, dst, size);
        }
        uint8_t* out = reinterpret_cast<uint8_t*>(dst);
        uint32_t done = 0;
        while (done < size) {
            uint64_t cur = relOffset + done;
            uint64_t blk = cur / CLUSTER_DATA_SIZE;
            uint64_t boff = cur % CLUSTER_DATA_SIZE;
            uint32_t chunk = (uint32_t)std::min<uint64_t>((uint64_t)(size - done), CLUSTER_DATA_SIZE - boff);
            const auto* cl = GetDecryptedClusterLocked(blk);
            if (!cl) {
                std::memset(out + done, 0, size - done);
                return false;
            }
            std::memcpy(out + done, cl->data() + boff, chunk);
            done += chunk;
        }
        return true;
    }

    bool ExtractMainDol(std::vector<uint8_t>& outDol) const {
        if (!isOpen || dolOffsetInPart == 0) {
            Log("[DISC] ExtractMainDol: disco non aperto o offset DOL mancante");
            return false;
        }
        uint8_t hdr[0x100] = {};
        if (!ReadPartition(dolOffsetInPart, hdr, sizeof(hdr))) {
            Log("[DISC] ExtractMainDol: lettura header DOL fallita");
            return false;
        }
        uint32_t maxEnd = 0x100;
        for (int i = 0; i < 18; ++i) {
            uint32_t off = ReadBE32(hdr + i * 4);
            uint32_t sz  = ReadBE32(hdr + 144 + i * 4);
            if (sz > 0 && off >= 0x100 && off + sz > maxEnd) {
                maxEnd = off + sz;
            }
        }
        if (maxEnd <= 0x100 || maxEnd > 64 * 1024 * 1024) {
            Log("[DISC] ExtractMainDol: dimensione DOL non valida (" + std::to_string(maxEnd) + " byte)");
            return false;
        }
        outDol.resize(maxEnd);
        std::memcpy(outDol.data(), hdr, 0x100);
        if (maxEnd > 0x100) {
            bool ok = ReadPartition(dolOffsetInPart + 0x100, outDol.data() + 0x100, maxEnd - 0x100);
            Log(std::string("[DISC] ExtractMainDol: ") + (ok ? "ok" : "lettura fallita") + ", " + std::to_string(maxEnd) + " byte");
            return ok;
        }
        Log("[DISC] ExtractMainDol: ok, 256 byte");
        return true;
    }
};

} // namespace WiiPort
