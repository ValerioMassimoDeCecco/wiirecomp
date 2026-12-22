#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <SDL.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "wii_types.hpp"

namespace WiiPort {

// Presenter Linux: XFB YUYV -> RGBA -> texture SDL2 con letterbox e filtro sharp/linear.
class SdlRenderer {
public:
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    bool device = false;
    uint32_t width = 1280;
    uint32_t height = 720;

    float displayAspect = 4.0f / 3.0f;
    bool interlaced = false;
    uint32_t fieldParity = 0;
    void SetDisplayAspect(float a) {
        if (a >= 0.5f && a <= 3.5f) displayAspect = a;
    }
    void SetInterlaced(bool v) { interlaced = v; }

    XfbDeinterlace deinterlace = XfbDeinterlace::Weave;
    void SetDeinterlace(XfbDeinterlace mode) { deinterlace = mode; }

    bool presentSharp = true;
    void SetPresentSharp(bool enabled) {
        presentSharp = enabled;
#ifdef SDL_VERSION_ATLEAST
#if SDL_VERSION_ATLEAST(2, 0, 12)
        if (texture) SDL_SetTextureScaleMode(texture, presentSharp ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
#endif
#endif
    }

    bool dumpPresentedFrame = false;
    bool dumpPresentedOnce = false;
    std::string dumpPresentedPath = "native_present.bmp";
    uint64_t lastDumpTick = 0;
    void SetPresentedFrameDump(bool enabled, const std::string& path = std::string()) {
        dumpPresentedFrame = enabled;
        if (!path.empty()) dumpPresentedPath = path;
    }
    void DumpNextPresentedFrame(const std::string& path) {
        dumpPresentedFrame = true;
        dumpPresentedOnce = true;
        if (!path.empty()) dumpPresentedPath = path;
    }

    bool resizeDirty = false;
    static constexpr uint32_t MAX_XFB_W = 720;
    static constexpr uint32_t MAX_XFB_H = 576;
    std::vector<uint32_t> rgbaBuffer;
    std::vector<uint8_t> xfbSnapshot;

    bool Initialize(SDL_Window* win, uint32_t w, uint32_t h) {
        window = win;
        width = w ? w : 1280;
        height = h ? h : 720;
        Log("[SDL2] Inizializzazione renderer " + std::to_string(width) + "x" + std::to_string(height) + "...");
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!renderer) {
            Log(std::string("[SDL2] Renderer accelerato non disponibile (") + SDL_GetError() + "): fallback software");
            renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        }
        if (!renderer) {
            Log(std::string("[SDL2] Creazione renderer fallita: ") + SDL_GetError());
            return false;
        }
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                    (int)MAX_XFB_W, (int)MAX_XFB_H);
        if (!texture) {
            Log(std::string("[SDL2] Creazione texture fallita: ") + SDL_GetError());
            SDL_DestroyRenderer(renderer);
            renderer = nullptr;
            return false;
        }
        rgbaBuffer.assign((size_t)MAX_XFB_W * MAX_XFB_H, 0xFF000000u);
        device = true;
        SetPresentSharp(presentSharp);
        Log("[SDL2] Pipeline SDL2 inizializzata con successo (" + std::to_string(width) + "x" + std::to_string(height) + ")");
        return true;
    }

    bool Resize(uint32_t w, uint32_t h) {
        if (!renderer || w == 0 || h == 0) return false;
        if (w == width && h == height) return true;
        Log("[SDL2] Resize: " + std::to_string(width) + "x" + std::to_string(height) + " -> " + std::to_string(w) + "x" + std::to_string(h));
        width = w;
        height = h;
        resizeDirty = true;
        return true;
    }

    static bool SaveRgbaBmp(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t rowPitch,
                            const std::string& path) {
        if (!rgba || w == 0 || h == 0) return false;
        std::ofstream out(path, std::ios::binary);
        if (!out.is_open()) return false;
        const uint32_t imageSize = w * h * 4u;
        #pragma pack(push, 1)
        struct BmpHeader {
            uint16_t bfType{0x4D42};
            uint32_t bfSize{0};
            uint16_t bfReserved1{0};
            uint16_t bfReserved2{0};
            uint32_t bfOffBits{54};
            uint32_t biSize{40};
            int32_t  biWidth{0};
            int32_t  biHeight{0};
            uint16_t biPlanes{1};
            uint16_t biBitCount{32};
            uint32_t biCompression{0};
            uint32_t biSizeImage{0};
            int32_t  biXPelsPerMeter{2835};
            int32_t  biYPelsPerMeter{2835};
            uint32_t biClrUsed{0};
            uint32_t biClrImportant{0};
        } hdr;
        #pragma pack(pop)
        hdr.bfSize = 54u + imageSize;
        hdr.biWidth = (int32_t)w;
        hdr.biHeight = -(int32_t)h;
        hdr.biSizeImage = imageSize;
        out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        std::vector<uint8_t> row((size_t)w * 4u);
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* s = rgba + (size_t)y * rowPitch;
            for (uint32_t x = 0; x < w; ++x) {
                row[(size_t)x * 4u + 0] = s[(size_t)x * 4u + 2];
                row[(size_t)x * 4u + 1] = s[(size_t)x * 4u + 1];
                row[(size_t)x * 4u + 2] = s[(size_t)x * 4u + 0];
                row[(size_t)x * 4u + 3] = 0xFF;
            }
            out.write(reinterpret_cast<const char*>(row.data()), (std::streamsize)row.size());
        }
        return out.good();
    }

    void RenderFrame(const std::vector<UniversalVertex>& vertices, const uint8_t* xfb = nullptr,
                     uint32_t fbWidth = 640, uint32_t fbHeight = 480, uint64_t xfbSeq = 0,
                     bool fieldMode = false, bool fieldIsTop = true) {
        (void)vertices;
        (void)xfbSeq;
        if (!device || !renderer || !texture) return;
        resizeDirty = false;

        if (fbWidth < 16 || fbWidth > MAX_XFB_W) fbWidth = 640;
        if (fbHeight < 16 || fbHeight > MAX_XFB_H) fbHeight = 480;
        uint32_t rows = fbHeight;

        if (xfb) {
            const size_t snapBytes = (size_t)fbWidth * fbHeight * 2u;
            if (xfbSnapshot.size() < snapBytes) xfbSnapshot.resize(snapBytes);
            std::memcpy(xfbSnapshot.data(), xfb, snapBytes);
            std::fill(rgbaBuffer.begin(), rgbaBuffer.end(), 0xFF000000u);
            rows = ConvertXfbToRgba(xfbSnapshot.data(), fbWidth, fbHeight,
                                    rgbaBuffer.data(), MAX_XFB_W,
                                    fieldMode, fieldIsTop,
                                    interlaced ? deinterlace : XfbDeinterlace::Weave,
                                    fieldParity == 0u);
            SDL_UpdateTexture(texture, nullptr, rgbaBuffer.data(), (int)(MAX_XFB_W * sizeof(uint32_t)));
            if (dumpPresentedFrame) {
                const uint64_t nowMs = GetTickCount64();
                if (dumpPresentedOnce || nowMs - lastDumpTick >= 500u) {
                    lastDumpTick = nowMs;
                    SaveRgbaBmp(reinterpret_cast<const uint8_t*>(rgbaBuffer.data()), fbWidth, rows,
                                MAX_XFB_W * 4u, dumpPresentedPath);
                    if (dumpPresentedOnce) { dumpPresentedOnce = false; dumpPresentedFrame = false; }
                }
            }
        }
        if (interlaced && !fieldMode) fieldParity ^= 1u;

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        if (xfb) {
            float lx = 0.0f, ly = 0.0f, lw = (float)width, lh = (float)height;
            ComputeLetterbox(width, height, displayAspect, lx, ly, lw, lh);
            SDL_Rect dst{(int)lx, (int)ly, (int)lw, (int)lh};
            SDL_Rect src{0, 0, (int)fbWidth, (int)rows};
            SDL_RenderCopy(renderer, texture, &src, &dst);
        }
        SDL_RenderPresent(renderer);
    }

    void Shutdown() {
        if (texture) { SDL_DestroyTexture(texture); texture = nullptr; }
        if (renderer) { SDL_DestroyRenderer(renderer); renderer = nullptr; }
        device = false;
    }
};

} // namespace WiiPort
