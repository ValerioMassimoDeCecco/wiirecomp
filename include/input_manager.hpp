#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#include <xinput.h>
#else
#include "platform_compat.hpp"
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include "wii_mouse_input.hpp"

#ifdef _WIN32
#pragma comment(lib, "xinput.lib")
#endif

namespace WiiPort {

// Stato virtuale unificato di un controller Wii (Wiimote + Nunchuk)
struct VirtualWiimoteState {
    // Puntatore Infrarossi (IR Pointing su schermo, normalizzato 0.0f .. 1.0f)
    float irX = 0.5f;
    float irY = 0.5f;
    uint16_t mouseDpad = 0;

    // Tasti Wiimote
    bool btnA     = false;
    bool btnB     = false;
    bool btn1     = false;
    bool btn2     = false;
    bool btnPlus  = false;
    bool btnMinus = false;
    bool btnHome  = false;
    bool dpadUp   = false;
    bool dpadDown = false;
    bool dpadLeft = false;
    bool dpadRight= false;

    // Nunchuk (Stick analogico [-1.0f .. 1.0f] e pulsanti dorsali C, Z)
    float nunchukStickX = 0.0f;
    float nunchukStickY = 0.0f;
    bool  btnC = false;
    bool  btnZ = false;

    // Classic Controller (stick sinistro/destro [-1..1], trigger L/R [0..1], B/X/Y/L/R/ZL/ZR)
    float rightStickX = 0.0f;
    float rightStickY = 0.0f;
    float triggerL = 0.0f;
    float triggerR = 0.0f;
    bool  ccBtnB = false;
    bool  btnX = false;
    bool  btnY = false;
    bool  btnL = false;
    bool  btnR = false;
    bool  btnZL = false;
    bool  btnZR = false;

    // Dati accelerometro / inclinazione (G-Sensor)
    float accelX = 0.0f;
    float accelY = 0.0f;
    float accelZ = 1.0f; // +1G (0x99) verticale in piano a riposo (asse Z Wiimote)

    // Giroscopio MotionPlus (deg/s, sintetizzato da mouse/stick destro)
    float gyroPitch = 0.0f;
    float gyroYaw = 0.0f;
    float gyroRoll = 0.0f;

    // Accelerometro Nunchuk (G, derivato dall'inclinazione dello stick)
    float nunchukAccelX = 0.0f;
    float nunchukAccelY = 0.0f;
    float nunchukAccelZ = 1.0f;

    // Feedback Wiimote (maschera LED giocatore 1-4 e motore rumble)
    uint8_t playerLeds = 0;
    bool    rumble = false;
};

inline std::wstring FormatWiimoteWindowTitle(uint8_t leds, bool rumble) {
#ifdef _WIN32
    std::wstring title = L"Wii Game - Native Windows Port (DirectX 12) [LED: ";
#else
    std::wstring title = L"Wii Game - Native Linux Port (SDL2) [LED: ";
#endif
    for (int i = 0; i < 4; ++i) {
        title.push_back((leds & (1u << i)) ? L'\u25CF' : L'\u25CB');
    }
    title += L"]";
    if (rumble) title += L" [RUMBLE]";
    return title;
}

class InputManager {
public:
    static constexpr WORD kRumbleMotorSpeed = 0xC000u;

    VirtualWiimoteState controllerState[4];
    bool xinputChecked[4]{};
    bool xinputConnected[4]{};
    bool appliedRumble[4]{};

    bool msgKeys[256]{};
    bool msgMouseL = false;
    bool msgMouseR = false;
    bool msgMouseM = false;

    static DWORD WriteXInputRumble(uint32_t slot, bool enabled) {
#ifdef _WIN32
        XINPUT_VIBRATION vib{};
        if (enabled) {
            vib.wLeftMotorSpeed  = kRumbleMotorSpeed;
            vib.wRightMotorSpeed = kRumbleMotorSpeed;
        }
        return XInputSetState((DWORD)slot, &vib);
#else
        (void)slot; (void)enabled;
        return 1; // nessun controller XInput su Linux: input_sdl gestisce il rumble
#endif
    }

    void ApplyFeedback(uint32_t slot, bool rumble, uint8_t leds) {
        if (slot >= 4) return;
        controllerState[slot].playerLeds = leds & 0x0Fu;
        controllerState[slot].rumble = rumble;
        if (rumble == appliedRumble[slot]) return;
        if (!xinputChecked[slot] || xinputConnected[slot] || !rumble) {
            const DWORD res = WriteXInputRumble(slot, rumble);
            xinputChecked[slot] = true;
            xinputConnected[slot] = (res == ERROR_SUCCESS);
            appliedRumble[slot] = (res == ERROR_SUCCESS) ? rumble : false;
        }
    }

    void Shutdown() {
        for (uint32_t i = 0; i < 4; ++i) {
            controllerState[i].rumble = false;
            controllerState[i].playerLeds = 0;
            if (appliedRumble[i]) {
                WriteXInputRumble(i, false);
                appliedRumble[i] = false;
            }
        }
    }

    static void ResetSlotInputs(VirtualWiimoteState& s) {
        s.mouseDpad = 0;
        s.btnA = s.btnB = s.btn1 = s.btn2 = false;
        s.btnPlus = s.btnMinus = s.btnHome = false;
        s.dpadUp = s.dpadDown = s.dpadLeft = s.dpadRight = false;
        s.nunchukStickX = s.nunchukStickY = 0.0f;
        s.btnC = s.btnZ = false;
        s.rightStickX = s.rightStickY = 0.0f;
        s.triggerL = s.triggerR = 0.0f;
        s.ccBtnB = s.btnX = s.btnY = s.btnL = s.btnR = s.btnZL = s.btnZR = false;
        s.gyroPitch = s.gyroYaw = s.gyroRoll = 0.0f;
    }

    // Applica una maschera di input da script (determinismo per test di parità visiva).
    // Bit: 0=A,1=B,2=1,3=2,4=Plus,5=Minus,6=Home,7=DUp,8=DDown,9=DLeft,10=DRight,
    //      11=C,12=Z,13=ZL,14=ZR,15=X,16=Y,17=L,18=R
    static void ApplyInputMask(VirtualWiimoteState& s, uint32_t mask) {
        ResetSlotInputs(s);
        s.btnA     = (mask & (1u << 0)) != 0;
        s.btnB     = (mask & (1u << 1)) != 0;
        s.btn1     = (mask & (1u << 2)) != 0;
        s.btn2     = (mask & (1u << 3)) != 0;
        s.btnPlus  = (mask & (1u << 4)) != 0;
        s.btnMinus = (mask & (1u << 5)) != 0;
        s.btnHome  = (mask & (1u << 6)) != 0;
        s.dpadUp   = (mask & (1u << 7)) != 0;
        s.dpadDown = (mask & (1u << 8)) != 0;
        s.dpadLeft = (mask & (1u << 9)) != 0;
        s.dpadRight= (mask & (1u << 10)) != 0;
        s.btnC     = (mask & (1u << 11)) != 0;
        s.btnZ     = (mask & (1u << 12)) != 0;
        s.btnZL    = (mask & (1u << 13)) != 0;
        s.btnZR    = (mask & (1u << 14)) != 0;
        s.btnX     = (mask & (1u << 15)) != 0;
        s.btnY     = (mask & (1u << 16)) != 0;
        s.btnL     = (mask & (1u << 17)) != 0;
        s.btnR     = (mask & (1u << 18)) != 0;
    }

    // --- Input deterministico da script (WII_INPUT_SCRIPT) ---
    // Formato: una maschera esadecimale per riga (frame N = riga N).
    // Linee vuote o che iniziano con '#' vengono ignorate.
    inline static std::vector<uint32_t> s_InputScript;
    inline static size_t s_InputScriptIdx = 0;
    inline static bool s_InputScriptActive = false;

    static bool LoadInputScript(const std::string& path) {
        s_InputScript.clear();
        s_InputScriptIdx = 0;
        s_InputScriptActive = false;
        std::ifstream file(path);
        if (!file.is_open()) return false;
        std::string line;
        while (std::getline(file, line)) {
            // trim
            size_t start = line.find_first_not_of(" \t\r\n");
            if (start == std::string::npos) continue;
            if (line[start] == '#') continue;
            size_t end = line.find_last_not_of(" \t\r\n");
            line = line.substr(start, end - start + 1);
            uint32_t mask = 0;
            bool ok = true;
            for (char c : line) {
                int v;
                if (c >= '0' && c <= '9') v = c - '0';
                else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                else { ok = false; break; }
                mask = (mask << 4) | (uint32_t)v;
            }
            if (ok) s_InputScript.push_back(mask);
        }
        s_InputScriptActive = !s_InputScript.empty();
        s_InputScriptIdx = 0;
        return s_InputScriptActive;
    }

    static bool NextInputMask(uint32_t& mask) {
        if (!s_InputScriptActive || s_InputScriptIdx >= s_InputScript.size()) return false;
        mask = s_InputScript[s_InputScriptIdx++];
        return true;
    }

    static bool IsInputScriptActive() { return s_InputScriptActive; }

    // Maschera del frame corrente; a script esaurito restituisce 0 (slot 0 neutro).
    static uint32_t NextScriptFrame() {
        uint32_t mask = 0;
        NextInputMask(mask);
        return mask;
    }

    // Accelerometro da inclinazione: asse longitudinale dal vettore (x,y) in [-1,1]^2
    static void TiltAccel(float x, float y, float& ax, float& ay, float& az) {
        ax = std::clamp(x * 0.6f, -1.0f, 1.0f);
        ay = std::clamp(y * 0.6f, -1.0f, 1.0f);
        const float rest = 1.0f - ax * ax - ay * ay;
        az = (rest > 0.001f) ? std::sqrt(rest) : 0.03f;
    }

    static float NormThumb(SHORT v) {
        return (v >= 0) ? (v / 32767.0f) : (v / 32768.0f);
    }

    // Aggiorna lo stato combinando Controller Xbox (XInput 0..3), Tastiera e Mouse di Windows (slot 0)
#ifdef _WIN32
    void Poll(HWND hwnd) {
        // 1. Controller 0..3 via XInput
        for (uint32_t slot = 0; slot < 4u; ++slot) {
            auto& s = controllerState[slot];
            ResetSlotInputs(s);

            XINPUT_STATE xstate{};
            if (XInputGetState((DWORD)slot, &xstate) == ERROR_SUCCESS) {
                const bool reconnected = !xinputConnected[slot];
                xinputChecked[slot] = true;
                xinputConnected[slot] = true;
                if (reconnected && s.rumble && !appliedRumble[slot]) {
                    if (WriteXInputRumble(slot, true) == ERROR_SUCCESS) {
                        appliedRumble[slot] = true;
                    }
                }
                const WORD buttons = xstate.Gamepad.wButtons;

                s.btnA      = (buttons & XINPUT_GAMEPAD_A) != 0;
                s.ccBtnB    = (buttons & XINPUT_GAMEPAD_B) != 0; // Stays strictly B (not RB/RT)
                s.btnB      = s.ccBtnB || (buttons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0 || (xstate.Gamepad.bRightTrigger > 30);
                s.btn1      = (buttons & XINPUT_GAMEPAD_X) != 0;
                s.btn2      = (buttons & XINPUT_GAMEPAD_Y) != 0;
                s.btnX      = s.btn1;
                s.btnY      = s.btn2;
                s.btnPlus   = (buttons & XINPUT_GAMEPAD_START) != 0;
                s.btnMinus  = (buttons & XINPUT_GAMEPAD_BACK) != 0;
                s.btnHome   = ((buttons & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) == (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER));

                s.dpadUp    = (buttons & XINPUT_GAMEPAD_DPAD_UP) != 0;
                s.dpadDown  = (buttons & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
                s.dpadLeft  = (buttons & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
                s.dpadRight = (buttons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0;

                // Stick sinistro -> Nunchuk / Classic / GC Stick (deadzone 12%)
                const float lx = NormThumb(xstate.Gamepad.sThumbLX);
                const float ly = NormThumb(xstate.Gamepad.sThumbLY);
                if (fabs(lx) > 0.12f) s.nunchukStickX = lx;
                if (fabs(ly) > 0.12f) s.nunchukStickY = ly;

                s.btnC     = (buttons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
                s.btnZ     = (xstate.Gamepad.bLeftTrigger > 30);
                s.triggerL = xstate.Gamepad.bLeftTrigger / 255.0f;
                s.triggerR = xstate.Gamepad.bRightTrigger / 255.0f;
                s.btnL     = (xstate.Gamepad.bLeftTrigger > 128);
                s.btnR     = (xstate.Gamepad.bRightTrigger > 128);
                s.btnZL    = (buttons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
                s.btnZR    = (buttons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0;

                // Stick destro -> Classic / GC C-Stick (deadzone 15%) e IR opzionale su slot 0
                const float rx = NormThumb(xstate.Gamepad.sThumbRX);
                const float ry = NormThumb(xstate.Gamepad.sThumbRY);
                if (fabs(rx) > 0.15f) s.rightStickX = rx;
                if (fabs(ry) > 0.15f) s.rightStickY = ry;
                if (slot == 0u && (fabs(rx) > 0.2f || fabs(ry) > 0.2f)) {
                    s.irX += rx * 0.02f;
                    s.irY -= ry * 0.02f;
                }

                // Giroscopio sintetico dallo stick destro + accelerometro da inclinazione
                s.gyroRoll = s.rightStickX * 300.0f;
                s.gyroPitch = s.rightStickY * 300.0f;
                s.gyroYaw = -s.rightStickX * 200.0f;
                TiltAccel(s.rightStickX, s.rightStickY, s.accelX, s.accelY, s.accelZ);
                TiltAccel(s.nunchukStickX, s.nunchukStickY, s.nunchukAccelX, s.nunchukAccelY, s.nunchukAccelZ);
            } else {
                xinputChecked[slot] = true;
                xinputConnected[slot] = false;
                appliedRumble[slot] = false;
            }
        }

        auto& st = controllerState[0];

        // Input deterministico da script (sovrascrive tastiera/mouse per slot 0).
        // Ogni chiamata avanza di un frame: riga N = stato del frame N; esaurito
        // lo script lo slot 0 resta neutro (mai tastiera/mouse reali).
        // shakeX/shakeY sono usati sia dal mouse (solo se non-script) sia dall'accelerometro
        // (sempre): dichiarati qui fuori dall'if/else per essere visibili in entrambi i rami.
        static float shakeX = 0.0f, shakeY = 0.0f;

        if (IsInputScriptActive()) {
            ApplyInputMask(st, NextScriptFrame());
        } else {
        // 2. Tastiera (quando la finestra ha il focus o tramite messaggi finestra)
        const bool hasFocus = (hwnd == nullptr) || (GetForegroundWindow() == hwnd);
        auto keyDown = [&](int vk) -> bool {
            if (vk >= 0 && vk < 256 && msgKeys[vk]) return true;
            return hasFocus && ((GetAsyncKeyState(vk) & 0x8000) != 0);
        };

        if (keyDown(VK_RETURN) || keyDown(VK_SPACE) || keyDown('K')) st.btnA = true;
        if (keyDown(VK_BACK) || keyDown(VK_RSHIFT) || keyDown('L') || keyDown('B')) { st.btnB = true; st.ccBtnB = true; }
        if (keyDown('Q') || keyDown('U') || keyDown('1')) { st.btn1 = true; st.btnX = true; }
        if (keyDown('E') || keyDown('I') || keyDown('2')) { st.btn2 = true; st.btnY = true; }
        if (keyDown('P') || keyDown('M') || keyDown(VK_F1)) st.btnPlus = true;
        if (keyDown(VK_TAB)) st.btnMinus = true;
        if (keyDown(VK_ESCAPE) || keyDown('H')) st.btnHome = true;

        if (keyDown(VK_UP))    st.dpadUp = true;
        if (keyDown(VK_DOWN))  st.dpadDown = true;
        if (keyDown(VK_LEFT))  st.dpadLeft = true;
        if (keyDown(VK_RIGHT)) st.dpadRight = true;

        if (keyDown('A')) st.nunchukStickX = -1.0f;
        if (keyDown('D')) st.nunchukStickX =  1.0f;
        if (keyDown('W')) st.nunchukStickY =  1.0f;
        if (keyDown('S')) st.nunchukStickY = -1.0f;

        if (keyDown(VK_NUMPAD4)) st.rightStickX = -1.0f;
        if (keyDown(VK_NUMPAD6)) st.rightStickX =  1.0f;
        if (keyDown(VK_NUMPAD8)) st.rightStickY =  1.0f;
        if (keyDown(VK_NUMPAD2)) st.rightStickY = -1.0f;

        if (keyDown(VK_LSHIFT) || keyDown('C')) { st.btnC = true; st.btnL = true; if (st.triggerL < 1.0f) st.triggerL = 1.0f; }
        if (keyDown(VK_CONTROL) || keyDown('Z')) { st.btnZ = true; st.btnR = true; if (st.triggerR < 1.0f) st.triggerR = 1.0f; }
        if (keyDown('R')) st.btnZL = true;
        if (keyDown('F')) st.btnZR = true;

        // 3. Mouse di Windows per il puntamento di precisione IR (solo se mosso/cliccato) + Click A/B
        static LONG prevMouseX = LONG_MIN, prevMouseY = LONG_MIN;
        static float prevMxF = 0.5f, prevMyF = 0.5f;
        POINT mousePos;
        bool mouseInside = false;
        if (hwnd && GetCursorPos(&mousePos) && ScreenToClient(hwnd, &mousePos)) {
            RECT rect;
            GetClientRect(hwnd, &rect);
            if (rect.right > 0 && rect.bottom > 0) {
                float mx = (float)mousePos.x / (float)rect.right;
                float my = (float)mousePos.y / (float)rect.bottom;

                if (mx >= 0.0f && mx <= 1.0f && my >= 0.0f && my <= 1.0f) {
                    mouseInside = true;
                    if (hasFocus) st.mouseDpad = MouseDpadButtons(mx, my);
                    if (prevMouseX == LONG_MIN) {
                        prevMouseX = mousePos.x;
                        prevMouseY = mousePos.y;
                    } else if (mousePos.x != prevMouseX || mousePos.y != prevMouseY ||
                               msgMouseL || msgMouseR) {
                        prevMouseX = mousePos.x;
                        prevMouseY = mousePos.y;
                        st.irX = mx;
                        st.irY = my;
                        // Velocita' del mouse -> gyro MotionPlus sintetico + impulso di shake
                        const float dx = mx - prevMxF;
                        const float dy = my - prevMyF;
                        st.gyroYaw = std::clamp(-dx * 1200.0f, -900.0f, 900.0f);
                        st.gyroPitch = std::clamp(dy * 1200.0f, -900.0f, 900.0f);
                        st.gyroRoll = std::clamp(-dx * 600.0f, -600.0f, 600.0f);
                        const float speed = std::sqrt(dx * dx + dy * dy);
                        if (speed > 0.06f) {
                            shakeX = std::clamp(dx * 6.0f, -1.5f, 1.5f);
                            shakeY = std::clamp(-dy * 6.0f, -1.5f, 1.5f);
                        }
                        prevMxF = mx;
                        prevMyF = my;
                    }
                } else {
                    prevMouseX = mousePos.x;
                    prevMouseY = mousePos.y;
                }
            }
        }
        if (msgMouseL || (hasFocus && mouseInside && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0)) st.btnA = true;
        if (msgMouseR || (hasFocus && mouseInside && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0)) { st.btnB = true; st.ccBtnB = true; }
        if (msgMouseM || (hasFocus && mouseInside && (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0)) st.btnPlus = true;
        if (hasFocus && mouseInside && (GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0) st.btnZ = true;
        if (hasFocus && mouseInside && (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0) st.btnC = true;
        }

        // Accelerometro slot 0: inclinazione dalla posizione IR (mouse/stick destro) +
        // impulso di shake decadente; il gyro da mouse (se presente) ha precedenza sullo stick.
        {
            float ax, ay, az;
            TiltAccel((0.5f - st.irX) * 1.4f, (st.irY - 0.5f) * 1.4f, ax, ay, az);
            shakeX *= 0.75f;
            shakeY *= 0.75f;
            st.accelX = std::clamp(ax + shakeX, -2.0f, 2.0f);
            st.accelY = std::clamp(ay + shakeY, -2.0f, 2.0f);
            st.accelZ = std::max(0.0f, az - std::fabs(shakeX) * 0.2f);
            TiltAccel(st.nunchukStickX, st.nunchukStickY, st.nunchukAccelX, st.nunchukAccelY, st.nunchukAccelZ);
        }

        // Clamp del puntatore su schermo [0.0f, 1.0f] e stick
        if (st.nunchukStickX < -1.0f) st.nunchukStickX = -1.0f;
        if (st.nunchukStickX >  1.0f) st.nunchukStickX =  1.0f;
        if (st.nunchukStickY < -1.0f) st.nunchukStickY = -1.0f;
        if (st.nunchukStickY >  1.0f) st.nunchukStickY =  1.0f;
        if (st.rightStickX < -1.0f) st.rightStickX = -1.0f;
        if (st.rightStickX >  1.0f) st.rightStickX =  1.0f;
        if (st.rightStickY < -1.0f) st.rightStickY = -1.0f;
        if (st.rightStickY >  1.0f) st.rightStickY =  1.0f;
        if (st.triggerL < 0.0f) st.triggerL = 0.0f;
        if (st.triggerL > 1.0f) st.triggerL = 1.0f;
        if (st.triggerR < 0.0f) st.triggerR = 0.0f;
        if (st.triggerR > 1.0f) st.triggerR = 1.0f;
        if (st.irX < 0.0f) st.irX = 0.0f;
        if (st.irX > 1.0f) st.irX = 1.0f;
        if (st.irY < 0.0f) st.irY = 0.0f;
        if (st.irY > 1.0f) st.irY = 1.0f;
    }
#else
    // Fallback senza XInput/SDL per i test core; il runtime Linux usa SdlInputManager.
    void Poll(void* hwnd = nullptr) {
        (void)hwnd;
        for (uint32_t slot = 0; slot < 4u; ++slot) {
            auto& s = controllerState[slot];
            ResetSlotInputs(s);
            xinputConnected[slot] = false;
            appliedRumble[slot] = false;
        }
        auto& st = controllerState[0];
        if (IsInputScriptActive()) {
            ApplyInputMask(st, NextScriptFrame());
        } else {
        auto keyDown = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        if (keyDown(VK_RETURN) || keyDown(VK_SPACE) || keyDown('K')) st.btnA = true;
        if (keyDown(VK_BACK) || keyDown(VK_RSHIFT) || keyDown('L') || keyDown('B')) { st.btnB = true; st.ccBtnB = true; }
        if (keyDown('Q') || keyDown('U') || keyDown('1')) { st.btn1 = true; st.btnX = true; }
        if (keyDown('E') || keyDown('I') || keyDown('2')) { st.btn2 = true; st.btnY = true; }
        if (keyDown('P') || keyDown('M') || keyDown(VK_F1)) st.btnPlus = true;
        if (keyDown(VK_TAB)) st.btnMinus = true;
        if (keyDown(VK_ESCAPE) || keyDown('H')) st.btnHome = true;
        if (keyDown(VK_UP)) st.dpadUp = true;
        if (keyDown(VK_DOWN)) st.dpadDown = true;
        if (keyDown(VK_LEFT)) st.dpadLeft = true;
        if (keyDown(VK_RIGHT)) st.dpadRight = true;
        if (keyDown('A')) st.nunchukStickX = -1.0f;
        if (keyDown('D')) st.nunchukStickX = 1.0f;
        if (keyDown('W')) st.nunchukStickY = 1.0f;
        if (keyDown('S')) st.nunchukStickY = -1.0f;
        if (keyDown(VK_LSHIFT) || keyDown('C')) { st.btnC = true; st.btnL = true; st.triggerL = 1.0f; }
        if (keyDown(VK_CONTROL) || keyDown('Z')) { st.btnZ = true; st.btnR = true; st.triggerR = 1.0f; }
        }
    }
#endif
};

} // namespace WiiPort
