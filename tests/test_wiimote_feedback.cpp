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
#include "config_manager.hpp"

namespace WiiPort { GameConfig g_Config; }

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

    // 8. Classic Controller extension: ID (00 00 A4 20 01 01), calibration checksum, 6-byte packed report, config.
    {
        DeviceUsbBt ccBt;
        ccBt.aclConnected = true;
        ccBt.intrDcid = 0x0041;
        ccBt.intrOpen = true;
        ccBt.SetExtension(WII_EXT_CLASSIC);
        CHECK(ccBt.HasExtension() && ccBt.extType == WII_EXT_CLASSIC);

        WiiBtPadInput ccPad{};
        ccPad.ccLeftX = 1.0f;   // 32 + 24 = 56 (0x38)
        ccPad.ccLeftY = -1.0f;  // 32 - 24 = 8  (0x08)
        ccPad.ccRightX = 1.0f;  // 16 + 12 = 28 (0x1C -> 0b11100)
        ccPad.ccRightY = -1.0f; // 16 - 12 = 4  (0x04)
        ccPad.ccTrigL = 1.0f;   // 31 (0x1F -> 0b11111)
        ccPad.ccTrigR = 0.0f;   // 0
        ccPad.ccButtons = WiiClassicBtn::A | WiiClassicBtn::ZL | WiiClassicBtn::R;

        // Read Classic Controller ID (0xA400FA, 6 bytes) unencrypted after writing 0x55 -> 0xA400F0
        auto initReg = MakeAclHidOut(0x0041, 0xA2, 0x16, { 0x04, 0xA4, 0x00, 0xF0, 0x01, 0x55 });
        ccBt.HandleAclOut(initReg.data(), (uint32_t)initReg.size(), ccPad);
        auto readId = MakeAclHidOut(0x0041, 0xA2, 0x17, { 0x04, 0xA4, 0x00, 0xFA, 0x00, 0x06 });
        ccBt.aclInQueue.clear();
        ccBt.HandleAclOut(readId.data(), (uint32_t)readId.size(), ccPad);
        CHECK(!ccBt.aclInQueue.empty());
        const auto& idPkt = ccBt.aclInQueue.back();
        // 8B HCI+L2CAP + 7B header (A1 21 btnLo btnHi size|err addrHi addrLo) + payload
        CHECK(idPkt.size() >= 21u && idPkt[9] == 0x21u);
        CHECK(idPkt[15] == 0x00u && idPkt[16] == 0x00u && idPkt[17] == 0xA4u &&
              idPkt[18] == 0x20u && idPkt[19] == 0x01u && idPkt[20] == 0x01u);

        // Read Classic calibration (0xA40020, 16 bytes) and verify WPAD checksums
        auto readCal = MakeAclHidOut(0x0041, 0xA2, 0x17, { 0x04, 0xA4, 0x00, 0x20, 0x00, 0x10 });
        ccBt.aclInQueue.clear();
        ccBt.HandleAclOut(readCal.data(), (uint32_t)readCal.size(), ccPad);
        CHECK(!ccBt.aclInQueue.empty());
        const auto& calPkt = ccBt.aclInQueue.back();
        CHECK(calPkt.size() >= 31u);
        uint32_t sum = 0;
        for (size_t i = 0; i < 14; ++i) sum += calPkt[15 + i];
        CHECK(calPkt[29] == (uint8_t)((sum + 0x55u) & 0xFFu));
        CHECK(calPkt[30] == (uint8_t)((sum + calPkt[29] + 0xAAu) & 0xFFu));

        // Verify packed 6-byte Classic input report in mode 0x32
        ccBt.reportMode = 0x32u;
        ccBt.aclInQueue.clear();
        ccBt.PushPeriodicInputReport(ccPad);
        CHECK(!ccBt.aclInQueue.empty());
        const auto& rep = ccBt.aclInQueue.back();
        // 8B HCI+L2CAP + {A1 32 blo bhi ext0..5} -> ext starts at [12]
        CHECK(rep.size() == 20u && rep[9] == 0x32u);
        CHECK(rep[12] == (uint8_t)(0x38u | ((0x1Cu & 0x18u) << 3))); // LX=0x38, RX[4:3]=3 -> 0xF8
        CHECK(rep[13] == (uint8_t)(0x08u | ((0x1Cu & 0x06u) << 5))); // LY=0x08, RX[2:1]=2 -> 0x88
        CHECK(rep[14] == (uint8_t)(0x04u | ((0x1Fu & 0x18u) << 2) | ((0x1Cu & 0x01u) << 7))); // RY=4, LT[4:3]=3, RX[0]=0
        CHECK(rep[15] == (uint8_t)(0x00u | ((0x1Fu & 0x07u) << 5))); // RT=0, LT[2:0]=7
        const uint16_t expActiveLow = (uint16_t)~(ccPad.ccButtons & 0xFFFEu);
        CHECK(rep[16] == (uint8_t)(expActiveLow & 0xFFu));
        CHECK(rep[17] == (uint8_t)(expActiveLow >> 8));

        // Verify WII_EXT_NONE clears attachment bit (0x02) in 0x20 status report and returns 0xFF ID
        ccBt.SetExtension(WII_EXT_NONE);
        CHECK(!ccBt.HasExtension());
        auto stOff = ccBt.BuildStatusReport(ccPad);
        CHECK((stOff[4] & 0x02u) == 0u);
        ccBt.aclInQueue.clear();
        ccBt.HandleAclOut(readId.data(), (uint32_t)readId.size(), ccPad);
        CHECK(ccBt.aclInQueue.back()[15] == 0xFFu && ccBt.aclInQueue.back()[20] == 0xFFu);

        // Verify GameConfig save/load round-trip preserves extension setting
        const std::string cfgPath = "test_classic_ext_cfg.ini";
        {
            GameConfig outCfg;
            outCfg.extension = "classic";
            outCfg.SaveToFile(cfgPath);
            GameConfig inCfg;
            CHECK(inCfg.LoadFromFile(cfgPath));
            CHECK(inCfg.extension == "classic");
            std::remove(cfgPath.c_str());
        }
    }

    // 9. Wiimote Speaker (0x14 enable, 0x19 mute, 0xA20001..07 config, 0x18 ADPCM-B + PCM8 decode).
    {
        DeviceUsbBt spkBt;
        spkBt.aclConnected = true;
        spkBt.intrDcid = 0x0041;
        spkBt.intrOpen = true;

        std::vector<int16_t> decoded;
        uint32_t lastRate = 0;
        spkBt.onSpeakerSamples = [&](const int16_t* s, size_t n, uint32_t sr) {
            decoded.assign(s, s + n);
            lastRate = sr;
        };

        auto pktEnable = MakeAclHidOut(0x0041, 0xA2, 0x14, { 0x04 });
        spkBt.HandleAclOut(pktEnable.data(), (uint32_t)pktEnable.size(), pad);
        // 0xA20001..07: format=0x00 (ADPCM), rate=0x07D0 (6000 Hz LE: D0 07), vol=0x40
        auto pktCfgAdpcm = MakeAclHidOut(0x0041, 0xA2, 0x16, { 0x04, 0xA2, 0x00, 0x01, 0x07, 0x00, 0x00, 0xD0, 0x07, 0x40, 0x00, 0x00 });
        spkBt.HandleAclOut(pktCfgAdpcm.data(), (uint32_t)pktCfgAdpcm.size(), pad);
        CHECK(spkBt.GetSpeakerSampleRate() == 6000u);

        auto pktAdpcm = MakeAclHidOut(0x0041, 0xA2, 0x18, { (uint8_t)(2u << 3), 0x12, 0x9A });
        spkBt.HandleAclOut(pktAdpcm.data(), (uint32_t)pktAdpcm.size(), pad);
        CHECK(lastRate == 6000u && decoded.size() == 4u && decoded[0] > 0 && decoded[2] < decoded[1]);

        // Muting drops speaker audio packets silently.
        auto pktMute = MakeAclHidOut(0x0041, 0xA2, 0x19, { 0x04 });
        spkBt.HandleAclOut(pktMute.data(), (uint32_t)pktMute.size(), pad);
        decoded.clear();
        spkBt.HandleAclOut(pktAdpcm.data(), (uint32_t)pktAdpcm.size(), pad);
        CHECK(decoded.empty());

        // Signed 8-bit PCM mode (format=0x40, rate=0x0FA0 -> 3000 Hz, vol=0xFF).
        auto pktUnmute = MakeAclHidOut(0x0041, 0xA2, 0x19, { 0x00 });
        spkBt.HandleAclOut(pktUnmute.data(), (uint32_t)pktUnmute.size(), pad);
        auto pktCfgPcm = MakeAclHidOut(0x0041, 0xA2, 0x16, { 0x04, 0xA2, 0x00, 0x01, 0x07, 0x00, 0x40, 0xA0, 0x0F, 0xFF, 0x00, 0x00 });
        spkBt.HandleAclOut(pktCfgPcm.data(), (uint32_t)pktCfgPcm.size(), pad);
        auto pktPcm = MakeAclHidOut(0x0041, 0xA2, 0x18, { (uint8_t)(2u << 3), 0x7F, 0x80 });
        spkBt.HandleAclOut(pktPcm.data(), (uint32_t)pktPcm.size(), pad);
        CHECK(lastRate == 3000u && decoded.size() == 2u && decoded[0] > 30000 && decoded[1] < -30000);
    }

    // 10. STM Power/Reset management (/dev/stm/immediate & async /dev/stm/eventhook).
    {
        std::vector<uint8_t> mem1(0x10000, 0);
        auto WriteBE32At = [&](uint32_t addr, uint32_t v) {
            mem1[addr + 0] = (uint8_t)(v >> 24);
            mem1[addr + 1] = (uint8_t)(v >> 16);
            mem1[addr + 2] = (uint8_t)(v >> 8);
            mem1[addr + 3] = (uint8_t)v;
        };
        auto ReadBE32At = [&](uint32_t addr) -> uint32_t {
            return ((uint32_t)mem1[addr + 0] << 24) | ((uint32_t)mem1[addr + 1] << 16) |
                   ((uint32_t)mem1[addr + 2] << 8) | mem1[addr + 3];
        };

        IOSIPCServer ios;
        auto SubmitIpcOpen = [&](uint32_t reqAddr, const char* devPath) -> int32_t {
            uint32_t pathAddr = 0x2000u;
            std::memcpy(&mem1[pathAddr], devPath, std::strlen(devPath) + 1);
            WriteBE32At(reqAddr + 0, (uint32_t)IOSCommand::Open);
            WriteBE32At(reqAddr + 12, pathAddr);
            std::vector<uint32_t> extra;
            CHECK(ios.ProcessRequest(mem1.data(), mem1.size(), nullptr, 0, reqAddr, &extra));
            return (int32_t)ReadBE32At(reqAddr + 4);
        };
        auto SubmitIoctl = [&](uint32_t reqAddr, int32_t fd, uint32_t code, uint32_t outAddr, uint32_t outLen,
                               std::vector<uint32_t>& extra) -> bool {
            WriteBE32At(reqAddr + 0, (uint32_t)IOSCommand::IOCtl);
            WriteBE32At(reqAddr + 8, (uint32_t)fd);
            WriteBE32At(reqAddr + 12, code);
            WriteBE32At(reqAddr + 16, 0u);
            WriteBE32At(reqAddr + 20, 0u);
            WriteBE32At(reqAddr + 24, outAddr);
            WriteBE32At(reqAddr + 28, outLen);
            return ios.ProcessRequest(mem1.data(), mem1.size(), nullptr, 0, reqAddr, &extra);
        };

        const int32_t fdImm = SubmitIpcOpen(0x1000u, "/dev/stm/immediate");
        const int32_t fdEh  = SubmitIpcOpen(0x1040u, "/dev/stm/eventhook");
        CHECK(fdImm >= 10 && fdEh >= 10);

        std::vector<uint32_t> extra;
        // EventHook blocks asynchronously when no event is pending.
        CHECK(!SubmitIoctl(0x1100u, fdEh, DeviceStm::IOCTL_EVENTHOOK, 0x3000u, 32u, extra));
        CHECK(!ios.IsStmResetHeld());
        CHECK(ios.TriggerResetEvent(true));
        CHECK(ios.IsStmResetHeld());
        std::vector<uint32_t> ready;
        ios.FlushStm(mem1.data(), mem1.size(), nullptr, 0, ready);
        CHECK(ready.size() == 1u && ready[0] == 0x1100u);
        CHECK(ReadBE32At(0x3000u) == WiiStmEvent::RESET && ReadBE32At(0x1104u) == 0u);
        ios.ReleaseResetButton();
        CHECK(!ios.IsStmResetHeld());

        // Re-arm and trigger POWER event (0x00000800).
        CHECK(!SubmitIoctl(0x1100u, fdEh, DeviceStm::IOCTL_EVENTHOOK, 0x3000u, 32u, extra));
        CHECK(ios.TriggerPowerEvent());
        ready.clear();
        ios.FlushStm(mem1.data(), mem1.size(), nullptr, 0, ready);
        CHECK(ready.size() == 1u && ReadBE32At(0x3000u) == WiiStmEvent::POWER);

        // IOCTL_RELEASE_EH (0x3002) wakes pending EventHook with 0 and Shutdown triggers callback.
        CHECK(!SubmitIoctl(0x1100u, fdEh, DeviceStm::IOCTL_EVENTHOOK, 0x3000u, 32u, extra));
        extra.clear();
        CHECK(SubmitIoctl(0x1200u, fdImm, DeviceStm::IOCTL_RELEASE_EH, 0x3040u, 32u, extra));
        CHECK(extra.size() == 1u && extra[0] == 0x1100u && ReadBE32At(0x3000u) == 0u);

        bool powerOffCalled = false;
        ios.GetStm()->onPowerOff = [&]() { powerOffCalled = true; };
        extra.clear();
        CHECK(SubmitIoctl(0x1200u, fdImm, DeviceStm::IOCTL_SHUTDOWN, 0x3040u, 32u, extra));
        CHECK(powerOffCalled && ios.GetStm()->shutdownRequested);
    }

    if (g_failures != 0) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("wiimote_feedback: all checks passed\n");
    return 0;
}
