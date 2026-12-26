#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <iostream>
#include <cstdint>
#include <cstdlib>
#include "wii_types.hpp"

namespace WiiPort {

// Gestione configurazione grafica, controlli e sistema salvata su file INI
struct GameConfig {
    // Grafica
    uint32_t windowWidth  = 1920;
    uint32_t windowHeight = 1080;
    bool     fullscreen   = false;
    bool     vsync        = true;
    float    aspectRatio  = 0.0f;  // Modalita' presenter stile Dolphin: 0=Auto (aspect VI, default: nessuna deformazione), -1=ForceWide (VI x 4:3, riempie il 16:9 deformando), -2=Stretch (finestra), >0 = aspect assoluto
    std::string deinterlace = "weave"; // "weave" = frame interlacciato intero (default, come Dolphin), "bob" = raddoppia le righe del campo corrente
    std::string gxFilter   = "hw";     // "hw" segue i bit TexMode0 (default), "fast" = point sampling livello 0
    std::string gxBackend  = "d3d12";  // "d3d12" = rasterizzazione/TEV GX su GPU (Windows), "cpu" = rasterizzatore software
    uint32_t targetFps    = 60;          // 60, 120, 144, 240

    // Audio
    float    masterVolume = 1.0f;        // 0.0f .. 1.0f

    // Input & Wiimote
    float    irSensitivity = 1.0f;
    float    stickDeadzone = 0.15f;
    std::string extension  = "nunchuk"; // "none", "nunchuk", "classic"

    // File System
    std::string nandDirectory = "./nand/";
    std::string dataDirectory = "./game_data/";

    bool LoadFromFile(const std::string& path = "config.ini") {
        std::vector<std::string> searchPaths = { path, "config.ini", "../config.ini", "../../config.ini" };
#ifdef _WIN32
        searchPaths.push_back("C:/Users/Valerio/Desktop/wiirecomp/config.ini");
#endif
        std::ifstream file;
        std::string loadedPath;
        for (const auto& p : searchPaths) {
            Log("[CONFIG] Provo path: " + p);
            file.open(p);
            if (file.is_open()) {
                loadedPath = p;
                break;
            }
            file.clear();
        }
        if (!file.is_open()) {
            Log("[CONFIG] Nessun config.ini trovato: uso i valori di default");
            return false;
        }
        Log("[CONFIG] File configurazione aperto: " + loadedPath);

        std::string line;
        size_t lineNo = 0;
        while (std::getline(file, line)) {
            ++lineNo;
            if (line.empty() || line[0] == '#' || line[0] == ';') {
                Log("[CONFIG] riga " + std::to_string(lineNo) + " ignorata (vuota/commento)");
                continue;
            }
            auto eq = line.find('=');
            if (eq == std::string::npos) {
                Log("[CONFIG] riga " + std::to_string(lineNo) + " ignorata (senza '='): " + line);
                continue;
            }

            std::string key = line.substr(0, eq);
            std::string val = line.substr(eq + 1);

            // Trim
            while (!key.empty() && key.back() == ' ') key.pop_back();
            while (!val.empty() && val.front() == ' ') val.erase(val.begin());
            while (!val.empty() && (val.back() == ' ' || val.back() == '\r')) val.pop_back();
            Log("[CONFIG] riga " + std::to_string(lineNo) + ": " + key + "=" + val);

            if (key == "width") windowWidth = std::stoul(val);
            else if (key == "height") windowHeight = std::stoul(val);
            else if (key == "fullscreen") fullscreen = (val == "1" || val == "true");
            else if (key == "vsync") vsync = (val == "1" || val == "true");
            else if (key == "aspectRatio") aspectRatio = std::stof(val);
            else if (key == "deinterlace") deinterlace = val;
            else if (key == "gx_filter") gxFilter = val;
            else if (key == "gx_backend") gxBackend = val;
            else if (key == "targetFps") targetFps = std::stoul(val);
            else if (key == "masterVolume") masterVolume = std::stof(val);
            else if (key == "extension") extension = val;
            else Log("[CONFIG] chiave sconosciuta ignorata: " + key);
        }

        Log("[CONFIG] Applicata configurazione " + loadedPath + ": " + std::to_string(windowWidth) + "x" +
            std::to_string(windowHeight) + " fullscreen=" + (fullscreen ? "1" : "0") +
            " vsync=" + (vsync ? "1" : "0") + " aspectRatio=" + std::to_string(aspectRatio) +
            " deinterlace=" + deinterlace + " gx_filter=" + gxFilter + " gx_backend=" + gxBackend + " targetFps=" + std::to_string(targetFps) +
            " masterVolume=" + std::to_string(masterVolume) + " extension=" + extension);
        std::cout << "[CONFIG] Caricata configurazione: " << windowWidth << "x" << windowHeight 
                  << " (VSync: " << (vsync ? "ON" : "OFF") << ")\n";
        return true;
    }

    void SaveToFile(const std::string& path = "config.ini") {
        std::ofstream file(path);
        if (!file.is_open()) {
            Log("[CONFIG] Impossibile salvare configurazione su " + path);
            return;
        }
        Log("[CONFIG] Salvataggio configurazione su " + path);

#ifdef _WIN32
        file << "# Wii Native Windows Port - Configurazione\n";
#else
        file << "# Wii Native Linux Port - Configurazione\n";
#endif
        file << "width=" << windowWidth << "\n";
        file << "height=" << windowHeight << "\n";
        file << "fullscreen=" << (fullscreen ? "1" : "0") << "\n";
        file << "vsync=" << (vsync ? "1" : "0") << "\n";
        file << "aspectRatio=" << aspectRatio << "\n";
        file << "deinterlace=" << deinterlace << "\n";
        file << "gx_filter=" << gxFilter << "\n";
        file << "gx_backend=" << gxBackend << "\n";
        file << "targetFps=" << targetFps << "\n";
        file << "masterVolume=" << masterVolume << "\n";
        file << "extension=" << extension << "\n";
    }
};

// Filtro texture GX: "hw" segue i bit TexMode0, "fast" (alias legacy
// WII_TEX_FILTER=nearest/point/off) forza il point sampling del livello 0.
inline bool GxFilterFollowsHardware(const std::string& value) {
    std::string mode;
    for (char c : value) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        mode += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
    }
    return !(mode == "fast" || mode == "nearest" || mode == "point" || mode == "off");
}

inline std::string ResolveGxFilterMode(const GameConfig& config) {
    if (const char* env = std::getenv("WII_GX_FILTER")) return env;
    if (const char* env = std::getenv("WII_TEX_FILTER")) return env;
    return config.gxFilter;
}

// Backend di esecuzione GX: "d3d12" (default, solo Windows) esegue rasterizzazione,
// TEV ed EFB sulla GPU DirectX 12; "cpu" usa il rasterizzatore software.
// WII_GX_BACKEND ha precedenza su gx_backend in config.ini.
inline std::string ResolveGxBackendMode(const GameConfig& config) {
    if (const char* env = std::getenv("WII_GX_BACKEND")) return env;
    return config.gxBackend;
}

inline bool GxBackendIsD3d12(const std::string& value) {
    std::string mode;
    for (char c : value) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        mode += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
    }
    return mode == "d3d12" || mode == "dx12" || mode == "hw" || mode == "gpu" || mode == "on" || mode == "true" || mode == "1";
}

extern GameConfig g_Config;

} // namespace WiiPort
