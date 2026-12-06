#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xinput.h>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

#pragma comment(lib, "xinput.lib")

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

    // Dati accelerometro / inclinazione (G-Sensor)
    float accelX = 0.0f;
    float accelY = 0.0f;
    float accelZ = 1.0f; // +1G (0x99) verticale in piano a riposo (asse Z Wiimote)

    // Feedback Wiimote (maschera LED giocatore 1-4 e motore rumble)
    uint8_t playerLeds = 0;
    bool    rumble = false;
};

inline std::wstring FormatWiimoteWindowTitle(uint8_t leds, bool rumble) {
    std::wstring title = L"Wii Game - Native Windows Port (DirectX 12) [LED: ";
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
        XINPUT_VIBRATION vib{};
        if (enabled) {
            vib.wLeftMotorSpeed  = kRumbleMotorSpeed;
            vib.wRightMotorSpeed = kRumbleMotorSpeed;
        }
        return XInputSetState((DWORD)slot, &vib);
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

    // Aggiorna lo stato combinando Controller Xbox (XInput), Tastiera e Mouse di Windows
    void Poll(HWND hwnd) {
        auto& st = controllerState[0];
        st.btnA = false;
        st.btnB = false;
        st.btn1 = false;
        st.btn2 = false;
        st.btnPlus = false;
        st.btnMinus = false;
        st.btnHome = false;
        st.dpadUp = false;
        st.dpadDown = false;
        st.dpadLeft = false;
        st.dpadRight = false;
        st.nunchukStickX = 0.0f;
        st.nunchukStickY = 0.0f;
        st.btnC = false;
        st.btnZ = false;

        // 1. Controller 0 (Giocatore 1) via XInput
        XINPUT_STATE xstate;
        ZeroMemory(&xstate, sizeof(XINPUT_STATE));

        if (XInputGetState(0, &xstate) == ERROR_SUCCESS) {
            const bool reconnected = !xinputConnected[0];
            xinputChecked[0] = true;
            xinputConnected[0] = true;
            if (reconnected && st.rumble && !appliedRumble[0]) {
                if (WriteXInputRumble(0, true) == ERROR_SUCCESS) {
                    appliedRumble[0] = true;
                }
            }
            WORD buttons = xstate.Gamepad.wButtons;

            st.btnA      = (buttons & XINPUT_GAMEPAD_A) != 0;
            st.btnB      = (buttons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0 || (buttons & XINPUT_GAMEPAD_B) != 0 || (xstate.Gamepad.bRightTrigger > 30);
            st.btn1      = (buttons & XINPUT_GAMEPAD_X) != 0;
            st.btn2      = (buttons & XINPUT_GAMEPAD_Y) != 0;
            st.btnPlus   = (buttons & XINPUT_GAMEPAD_START) != 0;
            st.btnMinus  = (buttons & XINPUT_GAMEPAD_BACK) != 0;
            st.btnHome   = ((buttons & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) == (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER));

            st.dpadUp    = (buttons & XINPUT_GAMEPAD_DPAD_UP) != 0;
            st.dpadDown  = (buttons & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
            st.dpadLeft  = (buttons & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
            st.dpadRight = (buttons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0;

            // Stick sinistro -> Nunchuk Stick (con deadzone 12%)
            float lx = (xstate.Gamepad.sThumbLX >= 0) ? (xstate.Gamepad.sThumbLX / 32767.0f) : (xstate.Gamepad.sThumbLX / 32768.0f);
            float ly = (xstate.Gamepad.sThumbLY >= 0) ? (xstate.Gamepad.sThumbLY / 32767.0f) : (xstate.Gamepad.sThumbLY / 32768.0f);
            if (fabs(lx) > 0.12f) st.nunchukStickX = lx;
            if (fabs(ly) > 0.12f) st.nunchukStickY = ly;

            st.btnC = (buttons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
            st.btnZ = (xstate.Gamepad.bLeftTrigger > 30);

            // Stick destro -> Simulazione puntatore IR con gamepad
            float rx = (float)xstate.Gamepad.sThumbRX / 32768.0f;
            float ry = (float)xstate.Gamepad.sThumbRY / 32768.0f;
            if (fabs(rx) > 0.2f || fabs(ry) > 0.2f) {
                st.irX += rx * 0.02f;
                st.irY -= ry * 0.02f;
            }
        } else {
            xinputChecked[0] = true;
            xinputConnected[0] = false;
            appliedRumble[0] = false;
        }

        // 2. Tastiera (quando la finestra ha il focus o tramite messaggi finestra)
        const bool hasFocus = (hwnd == nullptr) || (GetForegroundWindow() == hwnd);
        auto keyDown = [&](int vk) -> bool {
            if (vk >= 0 && vk < 256 && msgKeys[vk]) return true;
            return hasFocus && ((GetAsyncKeyState(vk) & 0x8000) != 0);
        };

        if (keyDown(VK_RETURN) || keyDown(VK_SPACE) || keyDown('K')) st.btnA = true;
        if (keyDown(VK_BACK) || keyDown(VK_RSHIFT) || keyDown('L') || keyDown('B')) st.btnB = true;
        if (keyDown('Q') || keyDown('U') || keyDown('1')) st.btn1 = true;
        if (keyDown('E') || keyDown('I') || keyDown('2')) st.btn2 = true;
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

        if (keyDown(VK_LSHIFT) || keyDown('C')) st.btnC = true;
        if (keyDown(VK_CONTROL) || keyDown('Z')) st.btnZ = true;

        // 3. Mouse di Windows per il puntamento di precisione IR (solo se mosso/cliccato) + Click A/B
        static LONG prevMouseX = LONG_MIN, prevMouseY = LONG_MIN;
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
                    }
                } else {
                    prevMouseX = mousePos.x;
                    prevMouseY = mousePos.y;
                }
            }
        }
        if (msgMouseL || (hasFocus && mouseInside && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0)) st.btnA = true;
        if (msgMouseR || (hasFocus && mouseInside && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0)) st.btnB = true;
        if (msgMouseM || (hasFocus && mouseInside && (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0)) st.btnPlus = true;
        if (hasFocus && mouseInside && (GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0) st.btnZ = true;
        if (hasFocus && mouseInside && (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0) st.btnC = true;

        // Clamp del puntatore su schermo [0.0f, 1.0f] e stick
        if (st.nunchukStickX < -1.0f) st.nunchukStickX = -1.0f;
        if (st.nunchukStickX >  1.0f) st.nunchukStickX =  1.0f;
        if (st.nunchukStickY < -1.0f) st.nunchukStickY = -1.0f;
        if (st.nunchukStickY >  1.0f) st.nunchukStickY =  1.0f;
        if (st.irX < 0.0f) st.irX = 0.0f;
        if (st.irX > 1.0f) st.irX = 1.0f;
        if (st.irY < 0.0f) st.irY = 0.0f;
        if (st.irY > 1.0f) st.irY = 1.0f;
    }
};

} // namespace WiiPort
