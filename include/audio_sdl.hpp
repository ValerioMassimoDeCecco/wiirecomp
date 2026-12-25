#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>
#include "wii_types.hpp"

namespace WiiPort {

// Audio Linux: un device SDL2 S16 stereo; il callback mixa AI DMA e speaker Wiimote.
class SdlAudioManager {
public:
    SDL_AudioDeviceID device = 0;
    uint32_t hostRate = 48000;
    float masterVolume = 1.0f;

private:
    std::mutex mtx;
    std::deque<int16_t> aiQueue;
    std::deque<int16_t> spkQueue;

    int32_t rsPrevL = 0, rsPrevR = 0;
    bool rsHasPrev = false;
    uint32_t rsPhase = 0;
    uint32_t rsSrcRate = 0;

    int32_t spkPrev = 0;
    bool spkHasPrev = false;
    uint32_t spkPhase = 0;
    uint32_t spkSrcRate = 0;

    static void SDLCALL AudioCallback(void* userdata, Uint8* stream, int len) {
        auto* self = static_cast<SdlAudioManager*>(userdata);
        int16_t* out = reinterpret_cast<int16_t*>(stream);
        const size_t frames = (size_t)len / (sizeof(int16_t) * 2u);
        std::lock_guard<std::mutex> lk(self->mtx);
        const float vol = self->masterVolume;
        for (size_t i = 0; i < frames; ++i) {
            int32_t l = 0, r = 0;
            if (self->aiQueue.size() >= 2) {
                l += self->aiQueue.front(); self->aiQueue.pop_front();
                r += self->aiQueue.front(); self->aiQueue.pop_front();
            }
            if (self->spkQueue.size() >= 2) {
                l += self->spkQueue.front(); self->spkQueue.pop_front();
                r += self->spkQueue.front(); self->spkQueue.pop_front();
            }
            l = std::clamp<int32_t>((int32_t)std::lround((float)l * vol), -32768, 32767);
            r = std::clamp<int32_t>((int32_t)std::lround((float)r * vol), -32768, 32767);
            out[i * 2u + 0] = (int16_t)l;
            out[i * 2u + 1] = (int16_t)r;
        }
    }

    void PushQueue(std::deque<int16_t>& q, const int16_t* data, size_t count) {
        std::lock_guard<std::mutex> lk(mtx);
        q.insert(q.end(), data, data + count);
        const size_t maxSamples = (size_t)hostRate * 2u * 2u; // ~2 s stereo
        while (q.size() > maxSamples) q.pop_front();
    }

public:
    void SetMasterVolume(float v) {
        std::lock_guard<std::mutex> lk(mtx);
        masterVolume = std::clamp(v, 0.0f, 1.0f);
    }

    bool Initialize(uint32_t sampleRate = 48000) {
        hostRate = sampleRate;
        Log("[AUDIO] Inizializzazione SDL2 audio (host " + std::to_string(sampleRate) + " Hz)...");
        if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO)) {
            if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
                Log(std::string("[AUDIO] SDL_InitSubSystem(AUDIO) fallita: ") + SDL_GetError());
                return false;
            }
        }
        SDL_AudioSpec want{};
        want.freq = (int)sampleRate;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        want.callback = &AudioCallback;
        want.userdata = this;
        SDL_AudioSpec have{};
        device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (device == 0) {
            Log(std::string("[AUDIO] SDL_OpenAudioDevice fallita: ") + SDL_GetError());
            return false;
        }
        SDL_PauseAudioDevice(device, 0);
        Log("[AUDIO] SDL2 pronto (PCM 16-bit Stereo @" + std::to_string(sampleRate) + " Hz)");
        return true;
    }

    void StreamSamples(const int16_t* samples, size_t sampleCount, uint32_t srcRate = 48000,
                       float gainL = 1.0f, float gainR = 1.0f) {
        if (!samples || sampleCount < 2 || device == 0) return;
        if (srcRate == 0) srcRate = hostRate;
        if (rsSrcRate != srcRate) { rsHasPrev = false; rsPhase = 0; rsSrcRate = srcRate; }
        uint32_t step = (uint32_t)(((uint64_t)srcRate << 16) / hostRate);
        if (step == 0) step = 65536;

        std::vector<int16_t> conv;
        conv.reserve(sampleCount + 4);
        const size_t pairs = sampleCount / 2;
        for (size_t i = 0; i < pairs; ++i) {
            int32_t curR = (int32_t)(int16_t)WII_BYTESWAP16((uint16_t)samples[i * 2 + 0]);
            int32_t curL = (int32_t)(int16_t)WII_BYTESWAP16((uint16_t)samples[i * 2 + 1]);
            curL = std::clamp((int32_t)std::lround((float)curL * gainL), -32768, 32767);
            curR = std::clamp((int32_t)std::lround((float)curR * gainR), -32768, 32767);
            if (!rsHasPrev) { rsPrevL = curL; rsPrevR = curR; rsHasPrev = true; continue; }
            while (rsPhase < 65536u) {
                int32_t outL = rsPrevL + (((curL - rsPrevL) * (int32_t)rsPhase) >> 16);
                int32_t outR = rsPrevR + (((curR - rsPrevR) * (int32_t)rsPhase) >> 16);
                conv.push_back((int16_t)std::clamp(outL, -32768, 32767));
                conv.push_back((int16_t)std::clamp(outR, -32768, 32767));
                rsPhase += step;
            }
            rsPhase -= 65536u;
            rsPrevL = curL;
            rsPrevR = curR;
        }
        if (!conv.empty()) PushQueue(aiQueue, conv.data(), conv.size());
    }

    void StreamSpeakerSamples(const int16_t* samples, size_t sampleCount, uint32_t sampleRate = 6000) {
        if (!samples || sampleCount == 0 || device == 0) return;
        const uint32_t sr = std::clamp<uint32_t>(sampleRate, 1000u, 48000u);
        if (spkSrcRate != sr) { spkHasPrev = false; spkPhase = 0; spkSrcRate = sr; }
        uint32_t step = (uint32_t)(((uint64_t)sr << 16) / hostRate);
        if (step == 0) step = 65536;
        std::vector<int16_t> conv;
        conv.reserve(sampleCount * 4u + 4u);
        for (size_t i = 0; i < sampleCount; ++i) {
            const int32_t cur = samples[i];
            if (!spkHasPrev) { spkPrev = cur; spkHasPrev = true; continue; }
            while (spkPhase < 65536u) {
                const int32_t out = spkPrev + (((cur - spkPrev) * (int32_t)spkPhase) >> 16);
                const int16_t s = (int16_t)std::clamp(out, -32768, 32767);
                conv.push_back(s);
                conv.push_back(s);
                spkPhase += step;
            }
            spkPhase -= 65536u;
            spkPrev = cur;
        }
        if (!conv.empty()) PushQueue(spkQueue, conv.data(), conv.size());
    }

    void Shutdown() {
        Log("[AUDIO] Arresto SDL2 audio...");
        if (device != 0) {
            SDL_CloseAudioDevice(device);
            device = 0;
        }
        std::lock_guard<std::mutex> lk(mtx);
        aiQueue.clear();
        spkQueue.clear();
        Log("[AUDIO] SDL2 audio arrestato");
    }
};

} // namespace WiiPort
