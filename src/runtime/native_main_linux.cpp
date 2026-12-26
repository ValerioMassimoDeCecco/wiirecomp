// Runtime nativo Linux: finestra/presenter SDL2, audio SDL2, input SDL2.
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include "wii_runtime.hpp"
#include "native_renderer_sdl.hpp"
#include "audio_sdl.hpp"
#include "input_sdl.hpp"
#include "config_manager.hpp"
#include "mod_engine.hpp"

namespace WiiPort {
    NativeWiiRuntime g_Memory;
    SdlRenderer      g_Renderer;
    SdlAudioManager  g_Audio;
    SdlInputManager  g_Input;
    GameConfig       g_Config;
    ModEngine        g_ModEngine;
}

using namespace WiiPort;

std::atomic<bool> g_IsRunning = true;
std::atomic<ULONGLONG> g_StmPowerDeadlineMs = 0;

extern int StartRecompiledGame();

static std::string WideToUtf8(const std::wstring& s) {
    std::string out;
    for (wchar_t wc : s) {
        uint32_t cp = (uint32_t)wc;
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

static bool SaveXfbRaw(const uint8_t* xfb, const std::string& path, uint32_t width, uint32_t height) {
    if (!xfb || path.empty() || width < 2 || height == 0) return false;
    std::ofstream out(path, std::ios::binary);
    if (!out.is_open()) return false;
    out.write(reinterpret_cast<const char*>(xfb), (std::streamsize)((size_t)width * height * 2u));
    out.close();
    std::ofstream meta(path + ".txt");
    if (meta.is_open()) meta << width << " " << height << "\n";
    return true;
}

static bool SaveXfbBmp(const uint8_t* xfb, const std::string& filename, uint32_t width = 640, uint32_t height = 480) {
    if (!xfb) return false;
    std::ofstream out(filename, std::ios::binary);
    if (!out.is_open()) return false;

    if (width < 16 || width > 720) width = 640;
    if (height < 16 || height > 576) height = 480;
    const uint32_t imageSize = width * height * 4;
    const uint32_t fileSize = 54 + imageSize;

    #pragma pack(push, 1)
    struct BMPHeader {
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

    hdr.bfSize = fileSize;
    hdr.biWidth = (int32_t)width;
    hdr.biHeight = -(int32_t)height;
    hdr.biSizeImage = imageSize;

    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));

    std::vector<uint32_t> pixels((size_t)width * height);
    ConvertXfbToRgba(xfb, width, height, pixels.data(), width, false, true,
                     XfbDeinterlace::Weave, true);
    for (uint32_t& p : pixels)
        p = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
    out.write(reinterpret_cast<const char*>(pixels.data()), imageSize);
    return out.good();
}

int main(int argc, char** argv) {
    __argc = argc;
    __argv = argv;

    FILE* fInit = fopen("native_runtime.log", "w");
    const bool logTruncated = (fInit != nullptr);
    if (fInit) fclose(fInit);

    Log("[BOOT] ============================================================");
    Log(std::string("[BOOT] Game_Native build commit: ") + WiiPort::BuildCommit());
    Log(std::string("[BOOT] Log file native_runtime.log: ") + (logTruncated ? "troncato, scrittura verbosa attiva" : "non apribile in scrittura"));
    Log("[PHASE 0/9] Avvio processo main (Linux nativo)");
    Log("[MAIN] Avvio Wii Native Linux Runtime (WiiRecomp, SDL2)...");

    // 0. Configurazione
    Log("[PHASE 1/9] Caricamento configurazione");
    if (!g_Config.LoadFromFile("config.ini")) {
        Log("[CONFIG] config.ini non trovato: uso valori di default ("
            + std::to_string(g_Config.windowWidth) + "x" + std::to_string(g_Config.windowHeight) +
            " extension=" + g_Config.extension + ")");
    }
    if (auto bt = g_Memory.ios.GetUsbBt()) {
        WiiPort::WiiExtType ext = WiiPort::WII_EXT_NUNCHUK;
        if (g_Config.extension == "classic") ext = WiiPort::WII_EXT_CLASSIC;
        else if (g_Config.extension == "none") ext = WiiPort::WII_EXT_NONE;
        bt->SetExtension(ext);
    }

    if (const char* ssaa = std::getenv("WII_SSAA")) {
        const uint32_t scale = (uint32_t)std::clamp(std::atoi(ssaa), 1, (int)WiiPort::GXCommandProcessor::MAX_INTERNAL_SCALE);
        g_Memory.gx.SetInternalScale(scale);
        if (scale > 1) Log("[GX] Internal supersampling x" + std::to_string(scale));
        else Log("[GX] WII_SSAA=" + std::string(ssaa) + " -> scala interna " + std::to_string(scale));
    }

    {
        std::string mode = g_Config.deinterlace;
        if (const char* env = std::getenv("WII_DEINTERLACE")) mode = env;
        bool ok = true;
        const WiiPort::XfbDeinterlace dm = WiiPort::ParseXfbDeinterlace(mode, &ok);
        if (!ok) Log("[VI] WII_DEINTERLACE/deinterlace non riconosciuto (\"" + mode + "\"): uso weave");
        g_Renderer.SetDeinterlace(dm);
        Log(std::string("[VI] Presentazione interlacciato: ") + (dm == WiiPort::XfbDeinterlace::Bob ? "bob" : "weave"));
    }
    {
        const std::string mode = WiiPort::ResolveGxFilterMode(g_Config);
        const bool hw = WiiPort::GxFilterFollowsHardware(mode);
        g_Memory.gx.SetTextureFilterEnabled(hw);
        Log(std::string("[GX] Filtro texture: ") + (hw ? "hw (segue TexMode0)" : "fast (point sampling livello 0)") +
            (mode.empty() ? "" : " [" + mode + "]"));
    }
    {
        std::string mode = "sharp";
        if (const char* env = std::getenv("WII_PRESENT_FILTER")) mode = env;
        const bool linear = (mode == "linear" || mode == "bilinear" || mode == "smooth" || mode == "off");
        g_Renderer.SetPresentSharp(!linear);
        Log(std::string("[VI] Ingrandimento presenter: ") + (linear ? "linear" : "sharp"));
    }
    if (const char* dumpPath = std::getenv("WII_PRESENT_DUMP")) {
        if (dumpPath[0] != '\0') {
            g_Renderer.SetPresentedFrameDump(true, dumpPath);
            Log(std::string("[VI] Dump del frame presentato su ") + dumpPath);
        }
    }

    static uint64_t s_DumpFrameAt = 0;
    static uint64_t s_QuitAfterFrames = 0;
    static bool s_DumpFrameDone = false;
    static std::string s_DumpPresentPath;
    static std::string s_XfbDumpPath;
    if (const char* env = std::getenv("WII_DUMP_FRAME")) s_DumpFrameAt = std::strtoull(env, nullptr, 10);
    if (const char* env = std::getenv("WII_QUIT_AFTER")) s_QuitAfterFrames = std::strtoull(env, nullptr, 10);
    if (const char* env = std::getenv("WII_PRESENT_DUMP")) s_DumpPresentPath = env;
    if (const char* env = std::getenv("WII_XFB_DUMP")) s_XfbDumpPath = env;
    if (s_DumpFrameAt != 0) {
        Log("[VI] Cattura deterministica: frame " + std::to_string(s_DumpFrameAt) +
            (s_XfbDumpPath.empty() ? "" : " (XFB su " + s_XfbDumpPath + ")"));
    }
    // Input deterministico da script (WII_INPUT_SCRIPT=<file>): una maschera
    // esadecimale per riga (frame N = riga N), sovrascrive tastiera/mouse slot 0.
    if (const char* scriptPath = std::getenv("WII_INPUT_SCRIPT")) {
        if (WiiPort::InputManager::LoadInputScript(scriptPath)) {
            Log("[INPUT] Script input caricato: " + std::string(scriptPath));
        } else {
            Log("[INPUT] WII_INPUT_SCRIPT impostato ma file non leggibile: " + std::string(scriptPath));
        }
    }

    // 1. Finestra SDL2
    Log("[PHASE 2/9] Creazione finestra SDL2 nativa");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        Log(std::string("[WINDOW] SDL_Init(VIDEO) fallita: ") + SDL_GetError());
        return 1;
    }
    Uint32 winFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN;
    if (g_Config.fullscreen) winFlags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    const std::string initialTitle = WideToUtf8(FormatWiimoteWindowTitle(0, false));
    SDL_Window* window = SDL_CreateWindow(initialTitle.c_str(),
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        (int)g_Config.windowWidth, (int)g_Config.windowHeight, winFlags);
    if (!window) {
        Log(std::string("[WINDOW] Creazione finestra fallita: ") + SDL_GetError());
        SDL_Quit();
        return 1;
    }
    int clientW = (int)g_Config.windowWidth;
    int clientH = (int)g_Config.windowHeight;
    SDL_GetWindowSize(window, &clientW, &clientH);

    Log("[PHASE 3/9] Inizializzazione renderer SDL2");
    if (!g_Renderer.Initialize(window, (uint32_t)std::max(clientW, 1), (uint32_t)std::max(clientH, 1))) {
        Log("[SDL2] Inizializzazione renderer non riuscita, prosecuzione in modalita headless.");
    } else {
        g_Renderer.RenderFrame(g_Memory.gx.vertexOutputBuffer, nullptr);
    }

    Log("[PHASE 4/9] Inizializzazione audio, input e callback IOS");
    g_Input.Init();
    if (!g_Audio.Initialize(48000)) {
        Log("[AUDIO] Inizializzazione SDL2 audio fallita: il gioco prosegue senza audio");
    }
    g_Audio.SetMasterVolume(g_Config.masterVolume);
    g_Memory.onAiDma = [](const int16_t* samples, uint32_t sampleCount, uint32_t sampleRate) {
        float gainL = 1.0f, gainR = 1.0f;
        const uint32_t v = g_Memory.aiVol;
        if (v != 0u) {
            gainL = (float)(v & 0xFFu) / 255.0f;
            gainR = (float)((v >> 8) & 0xFFu) / 255.0f;
        }
        g_Audio.StreamSamples(samples, sampleCount, sampleRate, gainL, gainR);
    };
    if (auto bt = g_Memory.ios.GetUsbBt()) {
        bt->onSpeakerSamples = [](const int16_t* samples, size_t count, uint32_t sampleRate) {
            g_Audio.StreamSpeakerSamples(samples, count, sampleRate);
        };
        Log("[AUDIO] Callback speaker Wiimote registrata");
    }
    {
        auto kbdReport = [window]() -> std::array<uint8_t, 8> {
            std::array<uint8_t, 8> rep{};
            const bool focus = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
            auto down = [&](int vk) -> bool {
                return g_Input.msgKeys[vk] || (focus && ((GetAsyncKeyState(vk) & 0x8000) != 0));
            };
            uint8_t mod = 0;
            if (down(VK_LCONTROL)) mod |= 0x01;
            if (down(VK_LSHIFT)) mod |= 0x02;
            if (down(VK_LMENU)) mod |= 0x04;
            if (down(VK_LWIN)) mod |= 0x08;
            if (down(VK_RCONTROL)) mod |= 0x10;
            if (down(VK_RSHIFT)) mod |= 0x20;
            if (down(VK_RMENU)) mod |= 0x40;
            rep[0] = mod;
            int n = 0;
            auto addKey = [&](bool pressed, uint8_t code) {
                if (pressed && n < 6) rep[2 + n++] = code;
            };
            for (int vk = 'A'; vk <= 'Z'; ++vk) addKey(down(vk), (uint8_t)(0x04 + (vk - 'A')));
            for (int i = 0; i < 9; ++i) addKey(down('1' + i), (uint8_t)(0x1E + i));
            addKey(down('0'), 0x27);
            addKey(down(VK_RETURN), 0x28);
            addKey(down(VK_ESCAPE), 0x29);
            addKey(down(VK_BACK), 0x2A);
            addKey(down(VK_TAB), 0x2B);
            addKey(down(VK_SPACE), 0x2C);
            for (int i = 0; i < 12; ++i) addKey(down(VK_F1 + i), (uint8_t)(0x3A + i));
            addKey(down(VK_RIGHT), 0x4F);
            addKey(down(VK_LEFT), 0x50);
            addKey(down(VK_DOWN), 0x51);
            addKey(down(VK_UP), 0x52);
            addKey(down(VK_HOME), 0x4A);
            addKey(down(VK_PRIOR), 0x4B);
            addKey(down(VK_NEXT), 0x4E);
            addKey(down(VK_END), 0x4D);
            addKey(down(VK_DELETE), 0x4C);
            addKey(down(VK_INSERT), 0x49);
            return rep;
        };
        if (auto oh0 = g_Memory.ios.GetUsbOh0()) oh0->pollKeyboard = kbdReport;
        if (auto hid = g_Memory.ios.GetUsbHid()) hid->pollKeyboard = kbdReport;
    }
    if (auto stm = g_Memory.ios.GetStm()) {
        stm->onPowerOff = []() { Log("[STM] Shutdown ricevuto dal titolo."); g_IsRunning = false; };
        stm->onHotReset = []() { Log("[STM] HotReset ricevuto dal titolo."); g_IsRunning = false; };
    }
    std::set_terminate([]() {
        char buf[256];
        snprintf(buf, sizeof(buf), "[CRASH] std::terminate guestPC=0x%08X sp=0x%08X lr=0x%08X curTh=0x%08X",
            g_GameContext.pc, g_GameContext.r[1], g_GameContext.lr, g_Memory.activeGuestThread);
        Log(buf);
        std::abort();
    });

    // 3. Thread CPU ricompilato
    Log("[PHASE 5/9] Avvio thread CPU ricompilata");
    std::thread gameThread([]() {
        try {
            int rc = StartRecompiledGame();
            char buf[160];
            snprintf(buf, sizeof(buf), "[NATIVE] StartRecompiledGame returned rc=%d guestPC=0x%08X lr=0x%08X",
                rc, g_GameContext.pc, g_GameContext.lr);
            Log(buf);
            if (rc != 0) g_IsRunning = false;
        } catch (const WiiPort::PPCLongJmpException& lj) {
            char buf[160];
            snprintf(buf, sizeof(buf), "[CRASH] Uncaught PPCLongJmpException target=0x%08X guestPC=0x%08X curTh=0x%08X",
                lj.targetLr, g_GameContext.pc, g_Memory.activeGuestThread);
            Log(buf);
        } catch (const std::exception& ex) {
            Log(std::string("[CRASH] std::exception in gameThread: ") + ex.what());
        } catch (...) {
            Log("[CRASH] Unknown exception in gameThread");
        }
    });

    auto requestClose = [&]() {
        Log("[WINDOW] Richiesta chiusura ricevuta");
        if (g_StmPowerDeadlineMs.load() == 0 && g_Memory.ios.TriggerPowerEvent()) {
            g_StmPowerDeadlineMs.store(GetTickCount64() + 2000ULL);
            Log("[STM] Pulsante POWER: evento inviato a /dev/stm/eventhook...");
            return;
        }
        g_IsRunning = false;
    };

    Log("[PHASE 6/9] Main loop SDL2 / presenter / input");
    while (g_IsRunning) {
        const ULONGLONG powerDeadline = g_StmPowerDeadlineMs.load();
        if (powerDeadline != 0 && GetTickCount64() >= powerDeadline) {
            Log("[STM] Timeout attesa shutdown ospite; chiusura runtime.");
            g_IsRunning = false;
            break;
        }
        if (g_Memory.guestExitRequested.load(std::memory_order_acquire)) {
            Log("[EXIT] Uscita ospite richiesta: chiusura runtime.");
            g_IsRunning = false;
            break;
        }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    if (g_IsRunning) requestClose();
                    break;
                case SDL_WINDOWEVENT:
                    if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                        ev.window.event == SDL_WINDOWEVENT_RESIZED) {
                        g_Renderer.Resize((uint32_t)std::max(ev.window.data1, 1),
                                          (uint32_t)std::max(ev.window.data2, 1));
                    } else if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                        if (g_IsRunning) requestClose();
                    } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                        for (bool& k : g_Input.msgKeys) k = false;
                        g_Input.msgMouseL = g_Input.msgMouseR = g_Input.msgMouseM = false;
                    }
                    break;
                case SDL_KEYDOWN: {
                    const int vk = SdlInputManager::VkFromScancode(ev.key.keysym.scancode);
                    if (vk >= 0 && vk < 256) g_Input.msgKeys[vk] = true;
                    if (vk == VK_F9 && !ev.key.repeat) {
                        g_Memory.ios.TriggerResetEvent(true);
                        Log("[STM] Pulsante RESET (F9) inviato a /dev/stm/eventhook.");
                    }
                    if (vk == VK_F10) {
                        Log("[INPUT] F10: richiesta chiusura runtime");
                        g_IsRunning = false;
                    }
                    break;
                }
                case SDL_KEYUP: {
                    const int vk = SdlInputManager::VkFromScancode(ev.key.keysym.scancode);
                    if (vk >= 0 && vk < 256) g_Input.msgKeys[vk] = false;
                    if (vk == VK_F9) g_Memory.ios.ReleaseResetButton();
                    break;
                }
                case SDL_MOUSEBUTTONDOWN:
                case SDL_MOUSEBUTTONUP: {
                    const bool down = ev.type == SDL_MOUSEBUTTONDOWN;
                    if (ev.button.button == SDL_BUTTON_LEFT) g_Input.msgMouseL = down;
                    else if (ev.button.button == SDL_BUTTON_RIGHT) g_Input.msgMouseR = down;
                    else if (ev.button.button == SDL_BUTTON_MIDDLE) g_Input.msgMouseM = down;
                    break;
                }
                default:
                    break;
            }
        }
        if (!g_IsRunning) break;

        g_Input.Poll(window);
        {
            const auto& st = g_Input.controllerState[0];
            uint16_t b = 0;
            if (st.dpadLeft)  b |= 0x0001u;
            if (st.dpadRight) b |= 0x0002u;
            if (st.dpadDown)  b |= 0x0004u;
            if (st.dpadUp)    b |= 0x0008u;
            if (st.btnPlus)   b |= 0x0010u;
            if (st.btn2)      b |= 0x0100u;
            if (st.btn1)      b |= 0x0200u;
            if (st.btnB)      b |= 0x0400u;
            if (st.btnA)      b |= 0x0800u;
            if (st.btnMinus)  b |= 0x1000u;
            if (st.btnHome)   b |= 0x8000u;
            g_Memory.wpadButtons.store(b | st.mouseDpad, std::memory_order_relaxed);
            auto& dst = g_Memory.ios.btPadInput[0];
            dst.buttons  = b;
            dst.irX      = st.irX;
            dst.irY      = st.irY;
            dst.nunchukX = st.nunchukStickX;
            dst.nunchukY = st.nunchukStickY;
            dst.nunchukC = st.btnC;
            dst.nunchukZ = st.btnZ;
            dst.accelX   = st.accelX;
            dst.accelY   = st.accelY;
            dst.accelZ   = st.accelZ;
            dst.gyroPitch = st.gyroPitch;
            dst.gyroYaw   = st.gyroYaw;
            dst.gyroRoll  = st.gyroRoll;
            dst.nunchukAccelX = st.nunchukAccelX;
            dst.nunchukAccelY = st.nunchukAccelY;
            dst.nunchukAccelZ = st.nunchukAccelZ;
            dst.ccLeftX  = st.nunchukStickX;
            dst.ccLeftY  = st.nunchukStickY;
            dst.ccRightX = st.rightStickX;
            dst.ccRightY = st.rightStickY;
            dst.ccTrigL  = st.triggerL;
            dst.ccTrigR  = st.triggerR;
            uint16_t cc = 0;
            if (st.btnA)      cc |= WiiPort::WiiClassicBtn::A;
            if (st.ccBtnB)    cc |= WiiPort::WiiClassicBtn::B;
            if (st.btnX)      cc |= WiiPort::WiiClassicBtn::X;
            if (st.btnY)      cc |= WiiPort::WiiClassicBtn::Y;
            if (st.btnL)      cc |= WiiPort::WiiClassicBtn::L;
            if (st.btnR)      cc |= WiiPort::WiiClassicBtn::R;
            if (st.btnZL)     cc |= WiiPort::WiiClassicBtn::ZL;
            if (st.btnZR)     cc |= WiiPort::WiiClassicBtn::ZR;
            if (st.btnPlus)   cc |= WiiPort::WiiClassicBtn::PLUS;
            if (st.btnMinus)  cc |= WiiPort::WiiClassicBtn::MINUS;
            if (st.btnHome)   cc |= WiiPort::WiiClassicBtn::HOME;
            if (st.dpadUp)    cc |= WiiPort::WiiClassicBtn::UP;
            if (st.dpadDown)  cc |= WiiPort::WiiClassicBtn::DOWN;
            if (st.dpadLeft)  cc |= WiiPort::WiiClassicBtn::LEFT;
            if (st.dpadRight) cc |= WiiPort::WiiClassicBtn::RIGHT;
            dst.ccButtons = cc;
        }
        for (uint32_t slot = 0; slot < 4u; ++slot) {
            const auto& s = g_Input.controllerState[slot];
            auto& gc = g_Memory.siPadInput[slot];
            gc.connected = (slot == 0u) ? true : g_Input.xinputConnected[slot];
            if (!gc.connected) {
                gc.buttons = 0;
                gc.stickX = gc.stickY = gc.substickX = gc.substickY = 128;
                gc.trigL = gc.trigR = 0;
                continue;
            }
            uint16_t gb = 0;
            if (s.dpadLeft)  gb |= 0x0001u;
            if (s.dpadRight) gb |= 0x0002u;
            if (s.dpadDown)  gb |= 0x0004u;
            if (s.dpadUp)    gb |= 0x0008u;
            if (s.btnZR)     gb |= 0x0010u;
            if (s.btnR)      gb |= 0x0020u;
            if (s.btnL)      gb |= 0x0040u;
            if (s.btnA)      gb |= 0x0100u;
            if (s.ccBtnB)    gb |= 0x0200u;
            if (s.btnX)      gb |= 0x0400u;
            if (s.btnY)      gb |= 0x0800u;
            if (s.btnPlus)   gb |= 0x1000u;
            gc.buttons   = gb;
            gc.stickX    = (uint8_t)std::clamp<int>(128 + (int)std::lround(s.nunchukStickX * 127.0f), 0, 255);
            gc.stickY    = (uint8_t)std::clamp<int>(128 + (int)std::lround(s.nunchukStickY * 127.0f), 0, 255);
            gc.substickX = (uint8_t)std::clamp<int>(128 + (int)std::lround(s.rightStickX * 127.0f), 0, 255);
            gc.substickY = (uint8_t)std::clamp<int>(128 + (int)std::lround(s.rightStickY * 127.0f), 0, 255);
            gc.trigL     = (uint8_t)std::clamp<int>((int)std::lround(s.triggerL * 255.0f), 0, 255);
            gc.trigR     = (uint8_t)std::clamp<int>((int)std::lround(s.triggerR * 255.0f), 0, 255);
        }
        {
            auto bt = g_Memory.ios.GetUsbBt();
            const uint8_t btLeds = bt ? bt->playerLeds.load(std::memory_order_relaxed) : 0u;
            const bool btRumble = bt ? bt->rumbleActive.load(std::memory_order_relaxed) : false;
            for (uint32_t slot = 0; slot < 4u; ++slot) {
                const bool rumble = g_Memory.siRumble[slot] || (slot == 0u && btRumble);
                g_Input.ApplyFeedback(slot, rumble, (slot == 0u) ? btLeds : 0u);
            }
            const bool titleRumble = g_Memory.siRumble[0] || btRumble;
            static uint8_t s_lastTitleLeds = 0;
            static bool s_lastTitleRumble = false;
            if (btLeds != s_lastTitleLeds || titleRumble != s_lastTitleRumble) {
                s_lastTitleLeds = btLeds;
                s_lastTitleRumble = titleRumble;
                const std::string title = WideToUtf8(FormatWiimoteWindowTitle(btLeds, titleRumble));
                SDL_SetWindowTitle(window, title.c_str());
            }
        }

        static uint64_t s_LastRenderedXfbSeq = ~0ULL;
        static uint64_t s_LastFieldSeq = 0;
        static ULONGLONG s_LastPresentTick = 0;
        const uint64_t curXfbSeq = g_Memory.xfbSeq.load(std::memory_order_acquire);
        const ULONGLONG nowTick = GetTickCount64();
        const bool xfbChanged = (curXfbSeq != s_LastRenderedXfbSeq);
        static const bool s_FieldsSeparate = []() {
            const char* env = std::getenv("WII_FIELDS");
            if (!env) return false;
            const std::string v = env;
            return v == "separate" || v == "fields" || v == "half" || v == "1";
        }();
        const bool fieldSeparated = g_Memory.ViInterlaced() && g_Memory.FieldSeparated();
        const bool fieldMode = fieldSeparated && s_FieldsSeparate;
        const uint64_t curFieldSeq = fieldMode ? g_Memory.viFieldSeq.load(std::memory_order_acquire) : 0;
        const bool fieldChanged = fieldMode && curFieldSeq != s_LastFieldSeq;
        const bool refreshDue = WiiPort::XfbRefreshDue(nowTick, s_LastPresentTick);
        if (g_Renderer.device && (xfbChanged || fieldChanged || g_Renderer.resizeDirty || refreshDue)) {
            float dispAspect = g_Config.aspectRatio;
            if (dispAspect == 0.0f || (dispAspect < 0.0f && dispAspect > -1.5f)) {
                const float va = g_Memory.GuestViAspect();
                if (va > 0.0f) {
                    dispAspect = (dispAspect < 0.0f) ? va * (4.0f / 3.0f) : va;
                } else if (dispAspect < 0.0f) {
                    dispAspect = 16.0f / 9.0f;
                } else {
                    const uint32_t fw = g_Memory.xfbWidth, fh = g_Memory.xfbHeight;
                    if (g_Memory.viRefreshHz == 50u) {
                        dispAspect = (fw >= 800u) ? (16.0f / 9.0f) : (4.0f / 3.0f);
                    } else {
                        const float r = fh ? ((float)fw / (float)fh) : (4.0f / 3.0f);
                        dispAspect = (r < 1.6f) ? (4.0f / 3.0f) : ((r < 2.0f) ? (16.0f / 9.0f) : r);
                    }
                }
            } else if (dispAspect <= -1.5f) {
                dispAspect = (g_Renderer.height > 0) ? (float)g_Renderer.width / (float)g_Renderer.height : (16.0f / 9.0f);
            }
            g_Renderer.SetDisplayAspect(dispAspect);
            g_Renderer.SetInterlaced(g_Memory.ViInterlaced() && !fieldMode);
            s_LastFieldSeq = curFieldSeq;
            if (!s_DumpFrameDone && s_DumpFrameAt != 0 && curXfbSeq >= s_DumpFrameAt) {
                s_DumpFrameDone = true;
                if (!s_DumpPresentPath.empty()) g_Renderer.DumpNextPresentedFrame(s_DumpPresentPath);
                if (!s_XfbDumpPath.empty() &&
                    SaveXfbRaw(fieldMode ? g_Memory.GetFieldHost() : g_Memory.GetXfbHost(),
                               s_XfbDumpPath, g_Memory.xfbWidth, g_Memory.xfbHeight)) {
                    Log("[VI] XFB grezzo salvato su " + s_XfbDumpPath);
                }
            }
            const uint8_t* xfbHostPtr = fieldMode ? g_Memory.GetFieldHost() : g_Memory.GetXfbHost();
            const uint64_t presentedSeq = g_Memory.xfbSeq.load(std::memory_order_acquire);
            g_Renderer.RenderFrame(g_Memory.gx.vertexOutputBuffer,
                                   xfbHostPtr,
                                   g_Memory.xfbWidth, g_Memory.xfbHeight, presentedSeq,
                                   fieldMode, g_Memory.viCurrentFieldTop);
            s_LastPresentTick = nowTick;
            g_Memory.frameReady = false;
            s_LastRenderedXfbSeq = presentedSeq;
        } else {
            Sleep(1);
        }

        static ULONGLONG s_StartTick = GetTickCount64();
        if (s_QuitAfterFrames != 0 && g_Prof.xfbCount.load(std::memory_order_relaxed) >= s_QuitAfterFrames) {
            Log("[LOOP] WII_QUIT_AFTER=" + std::to_string(s_QuitAfterFrames) + " frame raggiunti: uscita");
            g_IsRunning = false;
        }
        if (const char* exMs = std::getenv("WII_EXIT_MS")) {
            const ULONGLONG lim = std::strtoull(exMs, nullptr, 10);
            if (lim > 0 && (nowTick - s_StartTick) >= lim) {
                Log("[LOOP] WII_EXIT_MS=" + std::string(exMs) + " raggiunti: uscita");
                g_IsRunning = false;
            }
        }
    }

    Log("[PHASE 7/9] Uscita dal main loop");
    if (g_Memory.GetXfbHost()) {
        const uint32_t fbW = g_Memory.xfbWidth;
        const uint32_t fbH = g_Memory.xfbHeight;
        SaveXfbBmp(g_Memory.GetXfbHost(), "native_screenshot.bmp", fbW, fbH);
        if (const char* envPath = std::getenv("WII_SCREENSHOT_PATH")) {
            SaveXfbBmp(g_Memory.GetXfbHost(), envPath, fbW, fbH);
        }
    }
    if (gameThread.joinable()) gameThread.detach();
    g_Input.Shutdown();
    g_Audio.Shutdown();
    g_Renderer.Shutdown();
    SDL_Quit();
    Log("[PHASE 9/9] Chiusura completata con successo.");
    std::cout.flush();
    std::_Exit(0);
}
