#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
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

public:
    bool Initialize(uint32_t sampleRate = 48000) {
        if (FAILED(XAudio2Create(&xaudio2, 0, XAUDIO2_DEFAULT_PROCESSOR))) {
            std::cerr << "[AUDIO] Errore inizializzazione XAudio2\n";
            return false;
        }

        if (FAILED(xaudio2->CreateMasteringVoice(&masteringVoice))) {
            std::cerr << "[AUDIO] Errore creazione Mastering Voice\n";
            return false;
        }

        // Formato audio standard Wii: 16-bit Signed PCM, Stereo, 48000 Hz
        waveFormat.wFormatTag = WAVE_FORMAT_PCM;
        waveFormat.nChannels = 2; // Stereo
        waveFormat.nSamplesPerSec = sampleRate;
        waveFormat.wBitsPerSample = 16;
        waveFormat.nBlockAlign = (waveFormat.nChannels * waveFormat.wBitsPerSample) / 8;
        waveFormat.nAvgBytesPerSec = waveFormat.nSamplesPerSec * waveFormat.nBlockAlign;
        waveFormat.cbSize = 0;

        if (FAILED(xaudio2->CreateSourceVoice(&sourceVoice, &waveFormat))) {
            std::cerr << "[AUDIO] Errore creazione Source Voice\n";
            return false;
        }

        sourceVoice->Start(0);
        std::cout << "[AUDIO] XAudio2 pronto (PCM 16-bit Stereo @" << sampleRate << " Hz)\n";
        return true;
    }

    // Invia un blocco di campioni PCM letti dall'Audio Interface DMA in MEM1
    void StreamSamples(const int16_t* samples, size_t sampleCount) {
        if (!sourceVoice || !samples || sampleCount == 0) return;

        const size_t maxSamples = AUDIO_BUFFER_SIZE / sizeof(int16_t);
        const size_t batchTarget = 768; // ~12 ms @ 32 kHz stereo

        size_t offset = 0;
        while (offset < sampleCount) {
            size_t room = maxSamples - stagingSamples;
            size_t take = std::min(sampleCount - offset, room);
            for (size_t i = 0; i < take; ++i) {
                stagingBuffer[stagingSamples + i] = (int16_t)WII_BYTESWAP16((uint16_t)samples[offset + i]);
            }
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

    void Shutdown() {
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
    }
};

} // namespace WiiPort
