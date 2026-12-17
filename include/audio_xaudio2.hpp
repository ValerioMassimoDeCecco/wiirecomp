#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>
#include <iostream>
#include "wii_types.hpp"

#pragma comment(lib, "xaudio2.lib")

namespace WiiPort {

// Il sottosistema Audio Interface (AI) della Wii suona flussi PCM 16-bit Stereo a 32 kHz o 48 kHz
class XAudio2Manager {
private:
    IXAudio2* xaudio2 = nullptr;
    IXAudio2MasteringVoice* masteringVoice = nullptr;
    IXAudio2SourceVoice* sourceVoice = nullptr;
    WAVEFORMATEX waveFormat = {};

    static constexpr size_t AUDIO_BUFFER_SIZE = 4096;
    static constexpr size_t NUM_AUDIO_BUFFERS = 8;
    uint8_t doubleBuffer[NUM_AUDIO_BUFFERS][AUDIO_BUFFER_SIZE];
    int16_t stagingBuffer[AUDIO_BUFFER_SIZE / sizeof(int16_t)]{};
    size_t stagingSamples = 0;
    uint32_t currentBufferIndex = 0;

    uint32_t hostRate = 48000;
    // Stato ricampionatore lineare AI -> host (tra una chiamata e l'altra)
    int32_t rsPrevL = 0, rsPrevR = 0;
    bool rsHasPrev = false;
    uint32_t rsPhase = 0;
    uint32_t rsSrcRate = 0;

    IXAudio2SourceVoice* spkVoice = nullptr;
    uint32_t spkVoiceRate = 0;
    uint8_t spkBuffers[4][2048]{};
    uint32_t spkBufIdx = 0;
    std::mutex spkMtx;

public:
    void SetMasterVolume(float v) {
        if (masteringVoice) masteringVoice->SetVolume(std::clamp(v, 0.0f, 1.0f));
    }

    bool Initialize(uint32_t sampleRate = 48000) {
        hostRate = sampleRate;
        Log("[AUDIO] Inizializzazione XAudio2 (host " + std::to_string(sampleRate) + " Hz)...");
        if (FAILED(XAudio2Create(&xaudio2, 0, XAUDIO2_DEFAULT_PROCESSOR))) {
            std::cerr << "[AUDIO] Errore inizializzazione XAudio2\n";
            Log("[AUDIO] Errore inizializzazione XAudio2");
            return false;
        }
        Log("[AUDIO] XAudio2 creato");

        Log("[AUDIO] Creazione mastering voice...");
        if (FAILED(xaudio2->CreateMasteringVoice(&masteringVoice))) {
            std::cerr << "[AUDIO] Errore creazione Mastering Voice\n";
            Log("[AUDIO] Errore creazione Mastering Voice");
            return false;
        }
        Log("[AUDIO] Mastering voice creata");

        // Formato audio standard Wii: 16-bit Signed PCM, Stereo, 48000 Hz
        waveFormat.wFormatTag = WAVE_FORMAT_PCM;
        waveFormat.nChannels = 2; // Stereo
        waveFormat.nSamplesPerSec = sampleRate;
        waveFormat.wBitsPerSample = 16;
        waveFormat.nBlockAlign = (waveFormat.nChannels * waveFormat.wBitsPerSample) / 8;
        waveFormat.nAvgBytesPerSec = waveFormat.nSamplesPerSec * waveFormat.nBlockAlign;
        waveFormat.cbSize = 0;

        Log("[AUDIO] Creazione source voice stereo 16-bit...");
        if (FAILED(xaudio2->CreateSourceVoice(&sourceVoice, &waveFormat))) {
            std::cerr << "[AUDIO] Errore creazione Source Voice\n";
            Log("[AUDIO] Errore creazione Source Voice");
            return false;
        }

        sourceVoice->Start(0);
        std::cout << "[AUDIO] XAudio2 pronto (PCM 16-bit Stereo @" << sampleRate << " Hz)\n";
        Log("[AUDIO] XAudio2 pronto (PCM 16-bit Stereo @" + std::to_string(sampleRate) + " Hz)");
        return true;
    }

    // Campioni AI DMA: PCM16 big-endian in formato R,L, a srcRate (32/48 kHz).
    // Conversione: byteswap, scambio canali, guadagno AI, ricampionamento
    // lineare verso hostRate (stato persistente tra le chiamate).
    void StreamSamples(const int16_t* samples, size_t sampleCount, uint32_t srcRate = 48000,
                       float gainL = 1.0f, float gainR = 1.0f) {
        if (!samples || sampleCount < 2) return;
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
        if (!sourceVoice || conv.empty()) return;

        const size_t maxSamples = AUDIO_BUFFER_SIZE / sizeof(int16_t);
        const size_t batchTarget = 768; // ~8 ms @ 48 kHz stereo

        size_t offset = 0;
        while (offset < conv.size()) {
            size_t room = maxSamples - stagingSamples;
            size_t take = std::min(conv.size() - offset, room);
            for (size_t i = 0; i < take; ++i) stagingBuffer[stagingSamples + i] = conv[offset + i];
            stagingSamples += take;
            offset += take;

            if (stagingSamples >= batchTarget) {
                XAUDIO2_VOICE_STATE state;
                sourceVoice->GetState(&state);
                if (state.BuffersQueued < NUM_AUDIO_BUFFERS - 2) {
                    size_t bytesToCopy = stagingSamples * sizeof(int16_t);
                    std::memcpy(doubleBuffer[currentBufferIndex], stagingBuffer, bytesToCopy);

                    XAUDIO2_BUFFER buffer = {};
                    buffer.AudioBytes = (UINT32)bytesToCopy;
                    buffer.pAudioData = doubleBuffer[currentBufferIndex];
                    buffer.Flags = 0;

                    sourceVoice->SubmitSourceBuffer(&buffer);
                    currentBufferIndex = (currentBufferIndex + 1) % NUM_AUDIO_BUFFERS;
                }
                stagingSamples = 0;
            }
        }
    }

    // Stream mono 16-bit PCM samples from virtual Wiimote speaker (0x18 reports)
    void StreamSpeakerSamples(const int16_t* samples, size_t sampleCount, uint32_t sampleRate = 6000) {
        if (!samples || sampleCount == 0) return;
        std::lock_guard<std::mutex> lk(spkMtx);
        if (!xaudio2) return;
        const uint32_t sr = std::clamp<uint32_t>(sampleRate, 1000u, 48000u);
        if (!spkVoice || spkVoiceRate != sr) {
            if (spkVoice) {
                spkVoice->Stop();
                spkVoice->DestroyVoice();
                spkVoice = nullptr;
            }
            WAVEFORMATEX fmt = {};
            fmt.wFormatTag = WAVE_FORMAT_PCM;
            fmt.nChannels = 1;
            fmt.nSamplesPerSec = sr;
            fmt.wBitsPerSample = 16;
            fmt.nBlockAlign = 2;
            fmt.nAvgBytesPerSec = sr * 2u;
            if (FAILED(xaudio2->CreateSourceVoice(&spkVoice, &fmt))) {
                spkVoice = nullptr;
                return;
            }
            spkVoiceRate = sr;
            spkVoice->Start(0);
        }
        XAUDIO2_VOICE_STATE st{};
        spkVoice->GetState(&st);
        if (st.BuffersQueued >= 4) return;
        const size_t n = std::min<size_t>(sampleCount, sizeof(spkBuffers[0]) / sizeof(int16_t));
        const UINT32 bytes = (UINT32)(n * sizeof(int16_t));
        std::memcpy(spkBuffers[spkBufIdx], samples, bytes);
        XAUDIO2_BUFFER buf = {};
        buf.AudioBytes = bytes;
        buf.pAudioData = spkBuffers[spkBufIdx];
        if (SUCCEEDED(spkVoice->SubmitSourceBuffer(&buf))) {
            spkBufIdx = (spkBufIdx + 1u) & 3u;
        }
    }

    void Shutdown() {
        Log("[AUDIO] Arresto XAudio2...");
        {
            std::lock_guard<std::mutex> lk(spkMtx);
            if (spkVoice) {
                spkVoice->Stop();
                spkVoice->DestroyVoice();
                spkVoice = nullptr;
            }
            spkVoiceRate = 0;
        }
        if (sourceVoice) {
            sourceVoice->Stop();
            sourceVoice->DestroyVoice();
            sourceVoice = nullptr;
        }
        if (masteringVoice) {
            masteringVoice->DestroyVoice();
            masteringVoice = nullptr;
        }
        if (xaudio2) {
            xaudio2->Release();
            xaudio2 = nullptr;
        }
        Log("[AUDIO] XAudio2 arrestato");
    }
};

} // namespace WiiPort
