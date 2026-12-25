#pragma once
#include <cstdint>

namespace WiiPort {

// Map the pointer's position to the Wiimote directional buttons.
inline constexpr uint16_t MouseDpadButtons(float x, float y) {
    uint16_t buttons = 0;
    if (x < 0.35f) buttons |= 0x0001u;
    if (x > 0.65f) buttons |= 0x0002u;
    if (y > 0.65f) buttons |= 0x0004u;
    if (y < 0.35f) buttons |= 0x0008u;
    return buttons;
}

} // namespace WiiPort
