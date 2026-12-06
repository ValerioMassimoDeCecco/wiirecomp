// Regression test for Wiimote LED / rumble output reports (0x10..0x1A) and InputManager feedback.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "ios_ipc.hpp"
#include "input_manager.hpp"

using namespace WiiPort;

namespace {

int g_failures = 0;

void Check(bool condition, const char* what, int line) {
    if (!condition) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

std::vector<uint8_t> MakeAclHidOut(uint16_t cid, uint8_t hdr, uint8_t repId, const std::vector<uint8_t>& payload) {
    const uint16_t l2len = (uint16_t)(2u + payload.size());
    const uint16_t aclLen = (uint16_t)(4u + l2len);
    std::vector<uint8_t> pkt;
    pkt.reserve(8u + l2len);
    pkt.push_back(0x00);
    pkt.push_back(0x21); // handle 0x0100 + flags
    pkt.push_back((uint8_t)(aclLen & 0xFFu));
    pkt.push_back((uint8_t)(aclLen >> 8));
    pkt.push_back((uint8_t)(l2len & 0xFFu));
    pkt.push_back((uint8_t)(l2len >> 8));
    pkt.push_back((uint8_t)(cid & 0xFFu));
    pkt.push_back((uint8_t)(cid >> 8));
    pkt.push_back(hdr);
    pkt.push_back(repId);
    pkt.insert(pkt.end(), payload.begin(), payload.end());
    return pkt;
}

} // namespace

int main() {
    DeviceUsbBt bt;
    bt.aclConnected = true;
    bt.intrDcid = 0x0041;
    bt.intrOpen = true;
    WiiBtPadInput pad{};
    pad.buttons = 0x0800u;

    // 1. Report 0x11: LED1 (0x10) + rumble ON (0x01).
    {
        auto pkt = MakeAclHidOut(0x0041, 0xA2, 0x11, { 0x11 });
        bt.HandleAclOut(pkt.data(), (uint32_t)pkt.size(), pad);
        CHECK(bt.playerLeds.load() == 0x01u);
        CHECK(bt.rumbleActive.load() == true);
        CHECK(!bt.aclInQueue.empty());
        const auto& ack = bt.aclInQueue.back();
        // 4B HCI ACL + 4B L2CAP + {0xA1, 0x22, blo, bhi, 0x11, 0x00}
        CHECK(ack.size() == 14u);
        CHECK(ack[8] == 0xA1u && ack[9] == 0x22u && ack[12] == 0x11u && ack[13] == 0x00u);
    }

    // 2. Report 0x11: LED2 + LED4 (0xA0), rumble OFF (0x00).
    {
        auto pkt = MakeAclHidOut(0x0041, 0xA2, 0x11, { 0xA0 });
        bt.HandleAclOut(pkt.data(), (uint32_t)pkt.size(), pad);
        CHECK(bt.playerLeds.load() == 0x0Au);
        CHECK(bt.rumbleActive.load() == false);
    }

    // 3. Report 0x10 (Rumble only) toggles rumble without altering LEDs.
    {
        auto onPkt = MakeAclHidOut(0x0041, 0xA2, 0x10, { 0x01 });
        bt.HandleAclOut(onPkt.data(), (uint32_t)onPkt.size(), pad);
        CHECK(bt.rumbleActive.load() == true);
        CHECK(bt.playerLeds.load() == 0x0Au);

        auto offPkt = MakeAclHidOut(0x0041, 0xA2, 0x10, { 0x00 });
        bt.HandleAclOut(offPkt.data(), (uint32_t)offPkt.size(), pad);
        CHECK(bt.rumbleActive.load() == false);
        CHECK(bt.playerLeds.load() == 0x0Au);
    }

    // 4. Piggybacked rumble bit in 0x12, 0x15 (also verify LED bits in 0x20 status), and 0x16.
    {
        auto modePkt = MakeAclHidOut(0x0041, 0xA2, 0x12, { 0x01, 0x37 });
        bt.HandleAclOut(modePkt.data(), (uint32_t)modePkt.size(), pad);
        CHECK(bt.rumbleActive.load() == true);
        CHECK(bt.reportMode == 0x37u);

        auto statusReq = MakeAclHidOut(0x0041, 0xA2, 0x15, { 0x00 });
        bt.HandleAclOut(statusReq.data(), (uint32_t)statusReq.size(), pad);
        CHECK(bt.rumbleActive.load() == false);
        CHECK(!bt.aclInQueue.empty());
        const auto& st = bt.aclInQueue.back();
        // Status report 0x20: byte 12 (payload byte 4) = ((leds & 0xF) << 4) | ext(0x02).
        CHECK(st.size() == 16u);
        CHECK(st[8] == 0xA1u && st[9] == 0x20u);
        CHECK(st[12] == 0xA2u);

        auto writeReg = MakeAclHidOut(0x0041, 0xA2, 0x16, { 0x05, 0xA4, 0x00, 0xF0, 0x01, 0x55 });
        bt.HandleAclOut(writeReg.data(), (uint32_t)writeReg.size(), pad);
        CHECK(bt.rumbleActive.load() == true);
    }

    // 5. Truncated 0x11 packet (no payload byte) must not crash or corrupt state.
    {
        auto shortPkt = MakeAclHidOut(0x0041, 0xA2, 0x11, {});
        bt.HandleAclOut(shortPkt.data(), (uint32_t)shortPkt.size(), pad);
        CHECK(bt.playerLeds.load() == 0x0Au);
        CHECK(bt.rumbleActive.load() == true);
    }

    // 6. Disconnect and HCI_Reset clear LEDs and rumble.
    {
        const uint8_t discCmd[] = { 0x06, 0x04, 0x03, 0x00, 0x01, 0x13 };
        bt.HandleHciCmd(discCmd, sizeof(discCmd));
        CHECK(bt.playerLeds.load() == 0x00u);
        CHECK(bt.rumbleActive.load() == false);

        bt.aclConnected = true;
        bt.intrDcid = 0x0041;
        auto pkt = MakeAclHidOut(0x0041, 0xA2, 0x11, { 0xF1 });
        bt.HandleAclOut(pkt.data(), (uint32_t)pkt.size(), pad);
        CHECK(bt.playerLeds.load() == 0x0Fu);
        CHECK(bt.rumbleActive.load() == true);

        const uint8_t rstCmd[] = { 0x03, 0x0C, 0x00 };
        bt.HandleHciCmd(rstCmd, sizeof(rstCmd));
        CHECK(bt.playerLeds.load() == 0x00u);
        CHECK(bt.rumbleActive.load() == false);
    }

    // 7. InputManager feedback tracking + Shutdown + window title formatter.
    {
        InputManager input;
        input.ApplyFeedback(0, true, 0x03u);
        CHECK(input.controllerState[0].rumble == true);
        CHECK(input.controllerState[0].playerLeds == 0x03u);

        input.ApplyFeedback(0, false, 0x15u); // masked to low 4 bits
        CHECK(input.controllerState[0].rumble == false);
        CHECK(input.controllerState[0].playerLeds == 0x05u);

        input.ApplyFeedback(4, true, 0x0Fu); // out of range safely ignored
        input.Shutdown();
        CHECK(input.controllerState[0].rumble == false);
        CHECK(input.controllerState[0].playerLeds == 0x00u);

        CHECK(FormatWiimoteWindowTitle(0x00u, false) ==
              L"Wii Game - Native Windows Port (DirectX 12) [LED: \u25CB\u25CB\u25CB\u25CB]");
        CHECK(FormatWiimoteWindowTitle(0x01u, false) ==
              L"Wii Game - Native Windows Port (DirectX 12) [LED: \u25CF\u25CB\u25CB\u25CB]");
        CHECK(FormatWiimoteWindowTitle(0x09u, true) ==
              L"Wii Game - Native Windows Port (DirectX 12) [LED: \u25CF\u25CB\u25CB\u25CF] [RUMBLE]");
    }

    if (g_failures != 0) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("wiimote_feedback: all checks passed\n");
    return 0;
}
