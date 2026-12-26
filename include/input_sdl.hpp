#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "input_manager.hpp"

namespace WiiPort {

// Input Linux: SDL2 GameController 0..3 + tastiera/mouse per slot 0, condiviso con
// gli hook GetAsyncKeyState del codice generato tramite platform_compat.
class SdlInputManager {
public:
    VirtualWiimoteState controllerState[4];
    bool xinputConnected[4]{};
    bool appliedRumble[4]{};
    SDL_GameController* controllers[4]{};

    bool msgKeys[256]{};
    bool msgMouseL = false;
    bool msgMouseR = false;
    bool msgMouseM = false;

    static int VkFromScancode(SDL_Scancode sc) {
        if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'A' + (int)(sc - SDL_SCANCODE_A);
        if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (int)(sc - SDL_SCANCODE_1);
        if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return VK_F1 + (int)(sc - SDL_SCANCODE_F1);
        switch (sc) {
            case SDL_SCANCODE_0: return '0';
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
            case SDL_SCANCODE_ESCAPE: return VK_ESCAPE;
            case SDL_SCANCODE_BACKSPACE: return VK_BACK;
            case SDL_SCANCODE_TAB: return VK_TAB;
            case SDL_SCANCODE_SPACE: return VK_SPACE;
            case SDL_SCANCODE_LSHIFT: return VK_LSHIFT;
            case SDL_SCANCODE_RSHIFT: return VK_RSHIFT;
            case SDL_SCANCODE_LCTRL: return VK_LCONTROL;
            case SDL_SCANCODE_RCTRL: return VK_RCONTROL;
            case SDL_SCANCODE_LALT: return VK_LMENU;
            case SDL_SCANCODE_RALT: return VK_RMENU;
            case SDL_SCANCODE_LGUI: return VK_LWIN;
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
            case SDL_SCANCODE_EQUALS: case SDL_SCANCODE_KP_PLUS: return VK_OEM_PLUS;
            case SDL_SCANCODE_MINUS: case SDL_SCANCODE_KP_MINUS: return VK_OEM_MINUS;
            case SDL_SCANCODE_KP_0: return VK_NUMPAD0;
            case SDL_SCANCODE_KP_1: return VK_NUMPAD1;
            case SDL_SCANCODE_KP_2: return VK_NUMPAD2;
            case SDL_SCANCODE_KP_3: return VK_NUMPAD3;
            case SDL_SCANCODE_KP_4: return VK_NUMPAD4;
            case SDL_SCANCODE_KP_5: return VK_NUMPAD5;
            case SDL_SCANCODE_KP_6: return VK_NUMPAD6;
            case SDL_SCANCODE_KP_7: return VK_NUMPAD7;
            case SDL_SCANCODE_KP_8: return VK_NUMPAD8;
            case SDL_SCANCODE_KP_9: return VK_NUMPAD9;
            default: return 0;
        }
    }

    bool Init() {
        if (!(SDL_WasInit(SDL_INIT_GAMECONTROLLER) & SDL_INIT_GAMECONTROLLER)) {
            if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
                Log(std::string("[INPUT] SDL_InitSubSystem(GAMECONTROLLER) fallita: ") + SDL_GetError());
            }
        }
        for (int i = 0; i < SDL_NumJoysticks() && i < 4; ++i) {
            if (!SDL_IsGameController(i)) continue;
            controllers[i] = SDL_GameControllerOpen(i);
            if (controllers[i]) {
                xinputConnected[i] = true;
                Log(std::string("[INPUT] Controller ") + std::to_string(i) + ": " + SDL_GameControllerName(controllers[i]));
            }
        }
        return true;
    }

    void ApplyFeedback(uint32_t slot, bool rumble, uint8_t leds) {
        if (slot >= 4) return;
        controllerState[slot].playerLeds = leds & 0x0Fu;
        controllerState[slot].rumble = rumble;
        if (rumble == appliedRumble[slot]) return;
        if (controllers[slot]) {
#if SDL_VERSION_ATLEAST(2, 0, 9)
            const Uint16 strength = rumble ? 0xFFFF : 0;
            SDL_GameControllerRumble(controllers[slot], strength, strength, rumble ? 60000u : 0u);
#endif
            appliedRumble[slot] = rumble;
        } else {
            appliedRumble[slot] = false;
        }
    }

    void Shutdown() {
        for (uint32_t i = 0; i < 4; ++i) {
            if (controllers[i]) {
                ApplyFeedback(i, false, 0);
                SDL_GameControllerClose(controllers[i]);
                controllers[i] = nullptr;
            }
            controllerState[i].rumble = false;
            controllerState[i].playerLeds = 0;
            appliedRumble[i] = false;
            xinputConnected[i] = false;
        }
    }

    void Poll(SDL_Window* window) {
        // 1. GameController 0..3
        for (uint32_t slot = 0; slot < 4u; ++slot) {
            auto& s = controllerState[slot];
            InputManager::ResetSlotInputs(s);
            SDL_GameController* gc = controllers[slot];
            if (!gc) {
                xinputConnected[slot] = false;
                appliedRumble[slot] = false;
                continue;
            }
            xinputConnected[slot] = true;
            auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(gc, b) != 0; };
            auto axis = [&](SDL_GameControllerAxis a) -> float {
                return (float)SDL_GameControllerGetAxis(gc, a) / 32767.0f;
            };
            const float lt = std::clamp((float)SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 32767.0f, 0.0f, 1.0f);
            const float rt = std::clamp((float)SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.0f, 0.0f, 1.0f);
            const bool a = btn(SDL_CONTROLLER_BUTTON_A);
            const bool b = btn(SDL_CONTROLLER_BUTTON_B);
            const bool x = btn(SDL_CONTROLLER_BUTTON_X);
            const bool y = btn(SDL_CONTROLLER_BUTTON_Y);
            const bool lb = btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
            const bool rb = btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);

            s.btnA = a;
            s.ccBtnB = b;
            s.btnB = b || rb || rt > 0.12f;
            s.btn1 = x;
            s.btn2 = y;
            s.btnX = x;
            s.btnY = y;
            s.btnPlus = btn(SDL_CONTROLLER_BUTTON_START);
            s.btnMinus = btn(SDL_CONTROLLER_BUTTON_BACK);
            s.btnHome = lb && rb;
            s.dpadUp = btn(SDL_CONTROLLER_BUTTON_DPAD_UP);
            s.dpadDown = btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
            s.dpadLeft = btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
            s.dpadRight = btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);

            const float lx = axis(SDL_CONTROLLER_AXIS_LEFTX);
            const float ly = -axis(SDL_CONTROLLER_AXIS_LEFTY);
            if (std::fabs(lx) > 0.12f) s.nunchukStickX = lx;
            if (std::fabs(ly) > 0.12f) s.nunchukStickY = ly;
            s.btnC = lb;
            s.btnZ = lt > 0.12f;
            s.triggerL = lt;
            s.triggerR = rt;
            s.btnL = lt > 0.5f;
            s.btnR = rt > 0.5f;
            s.btnZL = lb;
            s.btnZR = rb;

            const float rx = axis(SDL_CONTROLLER_AXIS_RIGHTX);
            const float ry = -axis(SDL_CONTROLLER_AXIS_RIGHTY);
            if (std::fabs(rx) > 0.15f) s.rightStickX = rx;
            if (std::fabs(ry) > 0.15f) s.rightStickY = ry;
            if (slot == 0u && (std::fabs(rx) > 0.2f || std::fabs(ry) > 0.2f)) {
                s.irX += rx * 0.02f;
                s.irY -= ry * 0.02f;
            }
            s.gyroRoll = s.rightStickX * 300.0f;
            s.gyroPitch = s.rightStickY * 300.0f;
            s.gyroYaw = -s.rightStickX * 200.0f;
            InputManager::TiltAccel(s.rightStickX, s.rightStickY, s.accelX, s.accelY, s.accelZ);
            InputManager::TiltAccel(s.nunchukStickX, s.nunchukStickY, s.nunchukAccelX, s.nunchukAccelY, s.nunchukAccelZ);
        }

        // 2. Tastiera -> stato VK condiviso con gli hook generati + InputManager
        const Uint8* keys = SDL_GetKeyboardState(nullptr);
        const bool focused = window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS);
        for (int vk = 0; vk < 256; ++vk) { WiiHostSetKeyState(vk, false); msgKeys[vk] = false; }
        if (focused && !InputManager::IsInputScriptActive()) {
            for (int sc = 0; sc < SDL_NUM_SCANCODES; ++sc) {
                const int vk = VkFromScancode((SDL_Scancode)sc);
                if (vk && keys[sc]) {
                    WiiHostSetKeyState(vk, true);
                    msgKeys[vk] = true;
                }
            }
        }
        auto& st = controllerState[0];
        static float shakeX = 0.0f, shakeY = 0.0f;
        // Input deterministico da script (WII_INPUT_SCRIPT): sovrascrive tastiera/mouse
        // per lo slot 0; a script esaurito lo slot resta neutro.
        if (InputManager::IsInputScriptActive()) {
            InputManager::ApplyInputMask(st, InputManager::NextScriptFrame());
        } else {
        auto keyDown = [&](int vk) -> bool { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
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
        if (keyDown(VK_NUMPAD4)) st.rightStickX = -1.0f;
        if (keyDown(VK_NUMPAD6)) st.rightStickX = 1.0f;
        if (keyDown(VK_NUMPAD8)) st.rightStickY = 1.0f;
        if (keyDown(VK_NUMPAD2)) st.rightStickY = -1.0f;
        if (keyDown(VK_LSHIFT) || keyDown('C')) { st.btnC = true; st.btnL = true; st.triggerL = 1.0f; }
        if (keyDown(VK_CONTROL) || keyDown('Z')) { st.btnZ = true; st.btnR = true; st.triggerR = 1.0f; }
        if (keyDown('R')) st.btnZL = true;
        if (keyDown('F')) st.btnZR = true;

        // 3. Mouse -> IR/click (solo slot 0)
        static int prevMouseX = INT32_MIN, prevMouseY = INT32_MIN;
        static float prevMxF = 0.5f, prevMyF = 0.5f;
        int mx = 0, my = 0;
        const Uint32 mouseMask = SDL_GetMouseState(&mx, &my);
        if (window) {
            int ww = 0, wh = 0;
            SDL_GetWindowSize(window, &ww, &wh);
            if (ww > 0 && wh > 0) {
                const float fx = (float)mx / (float)ww;
                const float fy = (float)my / (float)wh;
                if (fx >= 0.0f && fx <= 1.0f && fy >= 0.0f && fy <= 1.0f) {
                    if (focused) st.mouseDpad = MouseDpadButtons(fx, fy);
                    if (prevMouseX == INT32_MIN) {
                        prevMouseX = mx; prevMouseY = my;
                    } else if (mx != prevMouseX || my != prevMouseY ||
                               (mouseMask & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK))) {
                        prevMouseX = mx; prevMouseY = my;
                        st.irX = fx; st.irY = fy;
                        const float dx = fx - prevMxF;
                        const float dy = fy - prevMyF;
                        st.gyroYaw = std::clamp(-dx * 1200.0f, -900.0f, 900.0f);
                        st.gyroPitch = std::clamp(dy * 1200.0f, -900.0f, 900.0f);
                        st.gyroRoll = std::clamp(-dx * 600.0f, -600.0f, 600.0f);
                        const float speed = std::sqrt(dx * dx + dy * dy);
                        if (speed > 0.06f) {
                            shakeX = std::clamp(dx * 6.0f, -1.5f, 1.5f);
                            shakeY = std::clamp(-dy * 6.0f, -1.5f, 1.5f);
                        }
                        prevMxF = fx; prevMyF = fy;
                    }
                } else {
                    prevMouseX = mx; prevMouseY = my;
                }
            }
        }
        if (mouseMask & SDL_BUTTON_LMASK) st.btnA = true;
        if (mouseMask & SDL_BUTTON_RMASK) { st.btnB = true; st.ccBtnB = true; }
        if (mouseMask & SDL_BUTTON_MMASK) st.btnPlus = true;
        if (mouseMask & SDL_BUTTON_X1MASK) st.btnZ = true;
        if (mouseMask & SDL_BUTTON_X2MASK) st.btnC = true;
        WiiHostSetKeyState(VK_LBUTTON, (mouseMask & SDL_BUTTON_LMASK) != 0);
        WiiHostSetKeyState(VK_RBUTTON, (mouseMask & SDL_BUTTON_RMASK) != 0);
        WiiHostSetKeyState(VK_MBUTTON, (mouseMask & SDL_BUTTON_MMASK) != 0);
        WiiHostSetKeyState(VK_XBUTTON1, (mouseMask & SDL_BUTTON_X1MASK) != 0);
        WiiHostSetKeyState(VK_XBUTTON2, (mouseMask & SDL_BUTTON_X2MASK) != 0);
        }

        // 4. Accelerometro slot 0 da IR + shake
        {
            float ax, ay, az;
            InputManager::TiltAccel((0.5f - st.irX) * 1.4f, (st.irY - 0.5f) * 1.4f, ax, ay, az);
            shakeX *= 0.75f;
            shakeY *= 0.75f;
            st.accelX = std::clamp(ax + shakeX, -2.0f, 2.0f);
            st.accelY = std::clamp(ay + shakeY, -2.0f, 2.0f);
            st.accelZ = std::max(0.0f, az - std::fabs(shakeX) * 0.2f);
            InputManager::TiltAccel(st.nunchukStickX, st.nunchukStickY, st.nunchukAccelX, st.nunchukAccelY, st.nunchukAccelZ);
        }
        st.nunchukStickX = std::clamp(st.nunchukStickX, -1.0f, 1.0f);
        st.nunchukStickY = std::clamp(st.nunchukStickY, -1.0f, 1.0f);
        st.rightStickX = std::clamp(st.rightStickX, -1.0f, 1.0f);
        st.rightStickY = std::clamp(st.rightStickY, -1.0f, 1.0f);
        st.triggerL = std::clamp(st.triggerL, 0.0f, 1.0f);
        st.triggerR = std::clamp(st.triggerR, 0.0f, 1.0f);
        st.irX = std::clamp(st.irX, 0.0f, 1.0f);
        st.irY = std::clamp(st.irY, 0.0f, 1.0f);
    }
};

} // namespace WiiPort
