#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace WiiPort {

enum class WiiPackKind : uint32_t {
    None        = 0,
    EmbeddedDol = 1,
    DiscPath    = 2,
};

#pragma pack(push, 1)
struct WiiPackFooter {
    char     magic[8];       // "WIIRPACK"
    uint32_t version;        // 1
    uint32_t kind;           // WiiPackKind
    uint64_t payloadOffset;
    uint64_t payloadSize;
};
#pragma pack(pop)

static_assert(sizeof(WiiPackFooter) == 32, "WiiPackFooter must be 32 bytes");

struct WiiPackPayload {
    WiiPackKind kind = WiiPackKind::None;
    std::vector<uint8_t> dolBytes;
    std::string discPathUtf8;
};

inline bool IsSupportedWiiFile(const std::filesystem::path& p) {
    std::wstring ext = p.extension().wstring();
    for (wchar_t& ch : ext) {
        if (ch >= L'A' && ch <= L'Z') ch = (wchar_t)(ch - L'A' + L'a');
    }
    return ext == L".dol" || ext == L".wbfs" || ext == L".iso";
}

inline bool WritePackedExecutable(const void* stubBytes,
                                  size_t stubSize,
                                  const std::filesystem::path& outExePath,
                                  const std::filesystem::path& inputPath,
                                  std::wstring& outError) {
    outError.clear();
    if (!stubBytes || stubSize == 0) {
        outError = L"Runtime stub vuoto o mancante.";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(inputPath, ec) || !std::filesystem::is_regular_file(inputPath, ec)) {
        outError = L"File di input non trovato.";
        return false;
    }

    std::wstring ext = inputPath.extension().wstring();
    for (wchar_t& ch : ext) {
        if (ch >= L'A' && ch <= L'Z') ch = (wchar_t)(ch - L'A' + L'a');
    }

    WiiPackKind kind = WiiPackKind::None;
    std::vector<uint8_t> payload;
    if (ext == L".dol") {
        kind = WiiPackKind::EmbeddedDol;
        const uint64_t fileSize = std::filesystem::file_size(inputPath, ec);
        if (ec || fileSize < 0x100u || fileSize > 64ull * 1024ull * 1024ull) {
            outError = L"Dimensione del file .dol non valida.";
            return false;
        }
        std::ifstream inDol(inputPath, std::ios::binary);
        if (!inDol.is_open()) {
            outError = L"Impossibile aprire il file .dol.";
            return false;
        }
        payload.resize((size_t)fileSize);
        if (!inDol.read(reinterpret_cast<char*>(payload.data()), (std::streamsize)fileSize)) {
            outError = L"Errore di lettura del file .dol.";
            return false;
        }
    } else if (ext == L".wbfs" || ext == L".iso") {
        kind = WiiPackKind::DiscPath;
        const auto absInput = std::filesystem::weakly_canonical(inputPath, ec);
        const std::filesystem::path& p = ec ? inputPath : absInput;
        const auto u8 = p.u8string();
        if (u8.empty() || u8.size() > 32768u) {
            outError = L"Percorso immagine disco non valido.";
            return false;
        }
        payload.assign(u8.begin(), u8.end());
    } else {
        outError = L"Estensione non supportata (usa .wbfs, .iso o .dol).";
        return false;
    }

    if (outExePath.has_parent_path()) {
        std::filesystem::create_directories(outExePath.parent_path(), ec);
    }
    std::ofstream out(outExePath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        outError = L"Impossibile creare il file eseguibile di destinazione.";
        return false;
    }

    WiiPackFooter footer{};
    std::memcpy(footer.magic, "WIIRPACK", 8);
    footer.version = 1;
    footer.kind = static_cast<uint32_t>(kind);
    footer.payloadOffset = (uint64_t)stubSize;
    footer.payloadSize = (uint64_t)payload.size();

    out.write(reinterpret_cast<const char*>(stubBytes), (std::streamsize)stubSize);
    out.write(reinterpret_cast<const char*>(payload.data()), (std::streamsize)payload.size());
    out.write(reinterpret_cast<const char*>(&footer), sizeof(footer));
    out.flush();
    if (!out.good()) {
        outError = L"Errore durante la scrittura dell'eseguibile.";
        return false;
    }
    return true;
}

inline bool ReadPackedPayload(const std::filesystem::path& exePath, WiiPackPayload& out) {
    out = {};
    std::error_code ec;
    const uint64_t fileSize = std::filesystem::file_size(exePath, ec);
    if (ec || fileSize < sizeof(WiiPackFooter)) return false;

    std::ifstream in(exePath, std::ios::binary);
    if (!in.is_open()) return false;

    WiiPackFooter footer{};
    in.seekg((std::streamoff)(fileSize - sizeof(WiiPackFooter)), std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(&footer), sizeof(footer))) return false;

    if (std::memcmp(footer.magic, "WIIRPACK", 8) != 0 || footer.version != 1) return false;
    if (footer.payloadSize == 0 || footer.payloadSize > 64ull * 1024ull * 1024ull) return false;
    if (footer.payloadOffset > fileSize - sizeof(WiiPackFooter)) return false;
    if (footer.payloadOffset + footer.payloadSize != fileSize - sizeof(WiiPackFooter)) return false;

    if (footer.kind == static_cast<uint32_t>(WiiPackKind::EmbeddedDol)) {
        out.kind = WiiPackKind::EmbeddedDol;
        out.dolBytes.resize((size_t)footer.payloadSize);
        in.seekg((std::streamoff)footer.payloadOffset, std::ios::beg);
        return (bool)in.read(reinterpret_cast<char*>(out.dolBytes.data()), (std::streamsize)footer.payloadSize);
    }
    if (footer.kind == static_cast<uint32_t>(WiiPackKind::DiscPath)) {
        if (footer.payloadSize > 32768u) return false;
        out.kind = WiiPackKind::DiscPath;
        out.discPathUtf8.resize((size_t)footer.payloadSize);
        in.seekg((std::streamoff)footer.payloadOffset, std::ios::beg);
        return (bool)in.read(out.discPathUtf8.data(), (std::streamsize)footer.payloadSize);
    }
    return false;
}

} // namespace WiiPort
