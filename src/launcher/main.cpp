// Launcher: trova un gioco Wii/GameCube in un lettore ottico fisico o in
// un'unita' ISO montata virtualmente e lo passa a WiiRecomp Studio.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>
#include "wbfs_reader.hpp"

using namespace WiiPort;

static std::string FindDiscDrive() {
    wchar_t drives[512] = {};
    const DWORD len = GetLogicalDriveStringsW(511, drives);
    if (len == 0) return {};
    for (const wchar_t* d = drives; *d; d += wcslen(d) + 1) {
        if (GetDriveTypeW(d) != DRIVE_CDROM) continue;
        std::string dev = "\\\\.\\";
        dev.push_back((char)d[0]);
        dev.push_back(':');
        if (DiscImageReader::IsDiscImage(dev)) return dev;
    }
    return {};
}

static std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, out.data(), n);
    out.pop_back();
    return out;
}

static bool LaunchStudio(const std::string& source, std::wstring& error) {
    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) {
        error = L"impossibile determinare il percorso del launcher";
        return false;
    }
    std::filesystem::path studio = std::filesystem::path(exe).parent_path() / L"WiiRecomp_Studio.exe";
    if (!std::filesystem::exists(studio)) {
        error = L"WiiRecomp_Studio.exe non trovato accanto al launcher: " + studio.wstring();
        return false;
    }
    std::wstring params = L"\"" + Widen(source) + L"\"";
    HINSTANCE res = ShellExecuteW(nullptr, L"open", studio.c_str(), params.c_str(),
                                  studio.parent_path().c_str(), SW_SHOWNORMAL);
    if ((INT_PTR)res <= 32) {
        error = L"avvio di WiiRecomp_Studio.exe fallito";
        return false;
    }
    return true;
}

int main(int argc, char** argv) {
    if (argc >= 2 && (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h")) {
        std::printf("Uso: WiiRecompLauncher.exe [unita' o immagine]\n"
                    "  Senza argomenti cerca un disco Wii/GameCube in un lettore ottico fisico o virtuale.\n"
                    "  Esempi: WiiRecompLauncher.exe D:   |   WiiRecompLauncher.exe \"C:\\giochi\\gioco.iso\"\n");
        return 0;
    }

    std::printf("[LAUNCHER] commit: %s\n", BuildCommit().c_str());

    std::string source = (argc >= 2) ? std::string(argv[1]) : FindDiscDrive();
    if (source.empty()) {
        std::fprintf(stderr, "[LAUNCHER] Nessun disco Wii/GameCube trovato in un lettore fisico o virtuale.\n");
        return 1;
    }

    const std::string normalized = DiscImageReader::NormalizePath(source);
    DiscImageReader reader;
    if (!reader.Open(normalized)) {
        std::fprintf(stderr, "[LAUNCHER] Impossibile leggere il disco/immagine: %s\n", source.c_str());
        return 1;
    }
    std::printf("[LAUNCHER] Gioco: %s - %s\n", reader.gameId.c_str(), reader.gameTitle.c_str());
    reader.Close();

    std::wstring err;
    if (!LaunchStudio(normalized, err)) {
        std::fprintf(stderr, "[LAUNCHER] %ls\n", err.c_str());
        return 1;
    }
    return 0;
}
