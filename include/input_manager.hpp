#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "wii_platform.hpp"
#if defined(_WIN32)
#include <xinput.h>
#pragma comment(lib, "xinput.lib")
#else
#include <SDL.h>
#endif
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <algorithm>

namespace WiiPort {

// Stato virtuale unificato di un controller Wii (Wiimote + Nunchuk)
struct VirtualWiimoteState {
    // Puntatore Infrarossi (IR Pointing su schermo, normalizzato 0.0f .. 1.0f)
    float irX = 0.5f;
    float irY = 0.5f;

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
#if defined(_WIN32)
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
#if !defined(_WIN32)
    SDL_GameController* sdlPads[4]{};
    bool sdlSubsystemTried = false;
    uint32_t sdlLastMouseButtons = 0;
#endif

    bool msgKeys[256]{};
    bool msgMouseL = false;
    bool msgMouseR = false;
    bool msgMouseM = false;

#if defined(_WIN32)
    static DWORD WriteXInputRumble(uint32_t slot, bool enabled) {
        XINPUT_VIBRATION vib{};
        if (enabled) {
            vib.wLeftMotorSpeed  = kRumbleMotorSpeed;
            vib.wRightMotorSpeed = kRumbleMotorSpeed;
        }
        return XInputSetState((DWORD)slot, &vib);
    }
#else
    DWORD WriteXInputRumble(uint32_t slot, bool enabled) {
        if (slot >= 4u || !sdlPads[slot]) return 1;
        const Uint16 strength = enabled ? (Uint16)kRumbleMotorSpeed : 0;
        const int rc = SDL_GameControllerRumble(sdlPads[slot], strength, strength, enabled ? 10000u : 0u);
        return rc == 0 ? 0u : 1u;
    }
#endif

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
#if !defined(_WIN32)
        for (uint32_t i = 0; i < 4; ++i) {
            if (sdlPads[i]) {
                SDL_GameControllerClose(sdlPads[i]);
                sdlPads[i] = nullptr;
            }
            xinputChecked[i] = false;
            xinputConnected[i] = false;
        }
#endif
    }

    static void ResetSlotInputs(VirtualWiimoteState& s) {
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
#if defined(_WIN32)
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
        static float shakeX = 0.0f, shakeY = 0.0f;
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
#else // !_WIN32: backend SDL2 (GameController + tastiera + mouse)
    static int ScancodeToVk(SDL_Scancode sc) {
        if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'A' + (sc - SDL_SCANCODE_A);
        if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
        if (sc == SDL_SCANCODE_0) return '0';
        if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return VK_F1 + (sc - SDL_SCANCODE_F1);
        switch (sc) {
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
            case SDL_SCANCODE_BACKSPACE: return VK_BACK;
            case SDL_SCANCODE_TAB: return VK_TAB;
            case SDL_SCANCODE_ESCAPE: return VK_ESCAPE;
            case SDL_SCANCODE_SPACE: return VK_SPACE;
            case SDL_SCANCODE_LEFT: return VK_LEFT;
            case SDL_SCANCODE_RIGHT: return VK_RIGHT;
            case SDL_SCANCODE_UP: return VK_UP;
            case SDL_SCANCODE_DOWN: return VK_DOWN;
            case SDL_SCANCODE_HOME: return VK_HOME;
            case SDL_SCANCODE_END: return VK_END;
            case SDL_SCANCODE_PAGEUP: return VK_PRIOR;
            case SDL_SCANCODE_PAGEDOWN: return VK_NEXT;
            case SDL_SCANCODE_INSERT: return VK_INSERT;
            case SDL_SCANCODE_DELETE: return VK_DELETE;
            case SDL_SCANCODE_LSHIFT: return VK_LSHIFT;
            case SDL_SCANCODE_RSHIFT: return VK_RSHIFT;
            case SDL_SCANCODE_LCTRL: return VK_LCONTROL;
            case SDL_SCANCODE_RCTRL: return VK_RCONTROL;
            case SDL_SCANCODE_LALT: return VK_LMENU;
            case SDL_SCANCODE_RALT: return VK_RMENU;
            case SDL_SCANCODE_LGUI: return VK_LWIN;
            case SDL_SCANCODE_KP_2: return VK_NUMPAD2;
            case SDL_SCANCODE_KP_4: return VK_NUMPAD4;
            case SDL_SCANCODE_KP_6: return VK_NUMPAD6;
            case SDL_SCANCODE_KP_8: return VK_NUMPAD8;
            default: return 0;
        }
    }

    bool IsKeyDown(int vk) const {
        return (vk >= 0 && vk < 256) ? msgKeys[vk] : false;
    }

    void EnsureSdlControllers() {
        if (!sdlSubsystemTried) {
            sdlSubsystemTried = true;
            if (SDL_WasInit(SDL_INIT_GAMECONTROLLER) == 0) {
                SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS);
            }
        }
        for (uint32_t i = 0; i < 4u; ++i) {
            if (sdlPads[i] && !SDL_GameControllerGetAttached(sdlPads[i])) {
                SDL_GameControllerClose(sdlPads[i]);
                sdlPads[i] = nullptr;
            }
        }
        if (SDL_WasInit(SDL_INIT_GAMECONTROLLER) == 0) return;
        const int n = SDL_NumJoysticks();
        for (int j = 0; j < n; ++j) {
            if (!SDL_IsGameController(j)) continue;
            bool alreadyOpen = false;
            for (uint32_t i = 0; i < 4u; ++i) {
                if (sdlPads[i] && SDL_GameControllerGetJoystick(sdlPads[i]) == SDL_JoystickFromInstanceID(SDL_JoystickGetDeviceInstanceID(j))) {
                    alreadyOpen = true;
                    break;
                }
            }
            if (alreadyOpen) continue;
            uint32_t freeSlot = 4u;
            for (uint32_t i = 0; i < 4u; ++i) if (!sdlPads[i]) { freeSlot = i; break; }
            if (freeSlot == 4u) break;
            sdlPads[freeSlot] = SDL_GameControllerOpen(j);
        }
    }

    void Poll(HWND hwnd) {
        EnsureSdlControllers();

        // 1. Controller 0..3 via SDL_GameController
        for (uint32_t slot = 0; slot < 4u; ++slot) {
            auto& s = controllerState[slot];
            ResetSlotInputs(s);
            SDL_GameController* pad = sdlPads[slot];
            if (pad && SDL_GameControllerGetAttached(pad)) {
                const bool reconnected = !xinputConnected[slot];
                xinputChecked[slot] = true;
                xinputConnected[slot] = true;
                if (reconnected && s.rumble && !appliedRumble[slot]) {
                    if (WriteXInputRumble(slot, true) == 0) appliedRumble[slot] = true;
                }
                auto btn = [&](SDL_GameControllerButton b) -> bool {
                    return SDL_GameControllerGetButton(pad, b) != 0;
                };
                auto axis = [&](SDL_GameControllerAxis a) -> float {
                    const Sint16 v = SDL_GameControllerGetAxis(pad, a);
                    return v >= 0 ? (float)v / 32767.0f : (float)v / 32768.0f;
                };
                auto trig = [&](SDL_GameControllerAxis a) -> float {
                    return std::clamp((float)SDL_GameControllerGetAxis(pad, a) / 32767.0f, 0.0f, 1.0f);
                };
                const bool bA = btn(SDL_CONTROLLER_BUTTON_A);
                const bool bB = btn(SDL_CONTROLLER_BUTTON_B);
                const bool bX = btn(SDL_CONTROLLER_BUTTON_X);
                const bool bY = btn(SDL_CONTROLLER_BUTTON_Y);
                const bool bLB = btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
                const bool bRB = btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
                const float tL = trig(SDL_CONTROLLER_AXIS_TRIGGERLEFT);
                const float tR = trig(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);

                s.btnA      = bA;
                s.ccBtnB    = bB;
                s.btnB      = s.ccBtnB || bRB || (tR > 0.12f);
                s.btn1      = bX;
                s.btn2      = bY;
                s.btnX      = s.btn1;
                s.btnY      = s.btn2;
                s.btnPlus   = btn(SDL_CONTROLLER_BUTTON_START);
                s.btnMinus  = btn(SDL_CONTROLLER_BUTTON_BACK);
                s.btnHome   = bLB && bRB;

                s.dpadUp    = btn(SDL_CONTROLLER_BUTTON_DPAD_UP);
                s.dpadDown  = btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
                s.dpadLeft  = btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
                s.dpadRight = btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);

                const float lx = axis(SDL_CONTROLLER_AXIS_LEFTX);
                const float ly = -axis(SDL_CONTROLLER_AXIS_LEFTY);
                if (fabs(lx) > 0.12f) s.nunchukStickX = lx;
                if (fabs(ly) > 0.12f) s.nunchukStickY = ly;

                s.btnC     = bLB;
                s.btnZ     = tL > 0.12f;
                s.triggerL = tL;
                s.triggerR = tR;
                s.btnL     = tL > 0.5f;
                s.btnR     = tR > 0.5f;
                s.btnZL    = bLB;
                s.btnZR    = bRB;

                const float rx = axis(SDL_CONTROLLER_AXIS_RIGHTX);
                const float ry = -axis(SDL_CONTROLLER_AXIS_RIGHTY);
                if (fabs(rx) > 0.15f) s.rightStickX = rx;
                if (fabs(ry) > 0.15f) s.rightStickY = ry;
                if (slot == 0u && (fabs(rx) > 0.2f || fabs(ry) > 0.2f)) {
                    s.irX += rx * 0.02f;
                    s.irY -= ry * 0.02f;
                }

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

        // 2. Tastiera via SDL_GetKeyboardState -> codici VK in msgKeys
        for (bool& k : msgKeys) k = false;
        if (const Uint8* keys = SDL_GetKeyboardState(nullptr)) {
            const int numKeys = SDL_NUM_SCANCODES;
            for (int sc = 0; sc < numKeys; ++sc) {
                if (!keys[sc]) continue;
                const int vk = ScancodeToVk((SDL_Scancode)sc);
                if (vk >= 0 && vk < 256) msgKeys[vk] = true;
            }
        }
        auto keyDown = [&](int vk) -> bool {
            return IsKeyDown(vk);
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

        // 3. Mouse via SDL (relativo alla finestra SDL passata come HWND)
        static int prevMouseX = INT32_MIN, prevMouseY = INT32_MIN;
        static float prevMxF = 0.5f, prevMyF = 0.5f;
        static float shakeX = 0.0f, shakeY = 0.0f;
        bool mouseInside = false;
        Uint32 mouseButtons = 0;
        if (hwnd) {
            SDL_Window* win = reinterpret_cast<SDL_Window*>(hwnd);
            const Uint32 focusFlags = SDL_GetWindowFlags(win);
            (void)focusFlags;
            int wx = 0, wy = 0, ww = 0, wh = 0;
            SDL_GetWindowPosition(win, &wx, &wy);
            SDL_GetWindowSize(win, &ww, &wh);
            int gx = 0, gy = 0;
            mouseButtons = SDL_GetGlobalMouseState(&gx, &gy);
            if (SDL_GetMouseFocus() == win) {
                int mxRaw = 0, myRaw = 0;
                mouseButtons = SDL_GetMouseState(&mxRaw, &myRaw);
                if (ww > 0 && wh > 0) {
                    const float mx = (float)mxRaw / (float)ww;
                    const float my = (float)myRaw / (float)wh;
                    if (mx >= 0.0f && mx <= 1.0f && my >= 0.0f && my <= 1.0f) {
                        mouseInside = true;
                        if (prevMouseX == INT32_MIN) {
                            prevMouseX = mxRaw;
                            prevMouseY = myRaw;
                        } else if (mxRaw != prevMouseX || myRaw != prevMouseY || msgMouseL || msgMouseR) {
                            prevMouseX = mxRaw;
                            prevMouseY = myRaw;
                            st.irX = mx;
                            st.irY = my;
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
                        prevMouseX = mxRaw;
                        prevMouseY = myRaw;
                    }
                }
            }
        }
        const bool mLeft   = msgMouseL || ((mouseButtons & SDL_BUTTON_LMASK) != 0);
        const bool mRight  = msgMouseR || ((mouseButtons & SDL_BUTTON_RMASK) != 0);
        const bool mMiddle = msgMouseM || ((mouseButtons & SDL_BUTTON_MMASK) != 0);
        const bool mX1     = (mouseButtons & SDL_BUTTON_X1MASK) != 0;
        const bool mX2     = (mouseButtons & SDL_BUTTON_X2MASK) != 0;
        if (mLeft) st.btnA = true;
        if (mRight) { st.btnB = true; st.ccBtnB = true; }
        if (mMiddle) st.btnPlus = true;
        if (mouseInside && mX1) st.btnZ = true;
        if (mouseInside && mX2) st.btnC = true;

        // Accelerometro slot 0: inclinazione dalla posizione IR + shake decadente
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
#endif
};

} // namespace WiiPort
