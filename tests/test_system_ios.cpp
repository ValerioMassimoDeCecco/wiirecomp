// Regression test per le funzioni di sistema Wii completate:
// MotionPlus (registri/report/passthrough), /dev/sdio, socket SO (/dev/net/ip/top),
// KD (/dev/net/kd/request), registri VI (formato -> refresh/altezza).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "wii_runtime.hpp"
#include "config_manager.hpp"

namespace WiiPort {
GameConfig g_Config;
NativeWiiRuntime g_Memory;
PPCContext g_GameContext;
}

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

namespace {

uint32_t Rd32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return WII_BYTESWAP32(v);
}
void Wr32(uint8_t* p, uint32_t v) {
    uint32_t b = WII_BYTESWAP32(v);
    std::memcpy(p, &b, 4);
}

std::vector<uint8_t> MakeAclHidOut(uint16_t cid, uint8_t hdr, uint8_t repId, const std::vector<uint8_t>& payload) {
    const uint16_t l2len = (uint16_t)(2u + payload.size());
    const uint16_t aclLen = (uint16_t)(4u + l2len);
    std::vector<uint8_t> pkt;
    pkt.reserve(8u + l2len);
    pkt.push_back(0x00);
    pkt.push_back(0x21);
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

void TestMotionPlus() {
    DeviceUsbBt bt;
    bt.aclConnected = true;
    bt.intrDcid = 0x0041;
    bt.intrOpen = true;
    WiiBtPadInput pad{};
    pad.gyroYaw = 100.0f; // fast mode (>60 deg/s)

    // ID MotionPlus a 0xA600FA prima dell'attivazione
    auto rdId = MakeAclHidOut(0x0041, 0xA2, 0x17, {0x04, 0xA6, 0x00, 0xFA, 0x00, 0x06});
    bt.aclInQueue.clear();
    bt.HandleAclOut(rdId.data(), (uint32_t)rdId.size(), pad);
    CHECK(!bt.aclInQueue.empty());
    const auto& idPkt = bt.aclInQueue.back();
    CHECK(idPkt.size() >= 21u && idPkt[15] == 0x00 && idPkt[16] == 0x00 && idPkt[17] == 0xA6 &&
          idPkt[18] == 0x20 && idPkt[19] == 0x00 && idPkt[20] == 0x05);

    // Calibration: primo byte noto a 0xA60020
    auto rdCal = MakeAclHidOut(0x0041, 0xA2, 0x17, {0x04, 0xA6, 0x00, 0x20, 0x00, 0x01});
    bt.aclInQueue.clear();
    bt.HandleAclOut(rdCal.data(), (uint32_t)rdCal.size(), pad);
    CHECK(!bt.aclInQueue.empty() && bt.aclInQueue.back()[15] == 0x78);

    // Attivazione: 0x04 -> 0xA600FE
    auto wrAct = MakeAclHidOut(0x0041, 0xA2, 0x16, {0x00, 0xA6, 0x00, 0xFE, 0x01, 0x04});
    bt.HandleAclOut(wrAct.data(), (uint32_t)wrAct.size(), pad);
    CHECK(bt.mpMode == 4);

    // 0xA400FA ora riporta l'ID MotionPlus attivo
    auto rdAct = MakeAclHidOut(0x0041, 0xA2, 0x17, {0x04, 0xA4, 0x00, 0xFA, 0x00, 0x06});
    bt.aclInQueue.clear();
    bt.HandleAclOut(rdAct.data(), (uint32_t)rdAct.size(), pad);
    const auto& actPkt = bt.aclInQueue.back();
    CHECK(actPkt.size() >= 21u && actPkt[17] == 0xA4 && actPkt[19] == 0x04 && actPkt[20] == 0x05);

    // Lettura 0xA600xx da attivato: errore HID 0x07
    bt.aclInQueue.clear();
    bt.HandleAclOut(rdId.data(), (uint32_t)rdId.size(), pad);
    CHECK(!bt.aclInQueue.empty() && (bt.aclInQueue.back()[12] & 0x0Fu) == 0x07u);

    // Report periodico 0x32 con dati gyro (yaw 100 deg/s -> raw 8366 = 0x20AE)
    bt.reportMode = 0x32;
    bt.aclInQueue.clear();
    bt.PushPeriodicInputReport(pad);
    const auto& rep = bt.aclInQueue.back();
    CHECK(rep.size() == 20u);
    CHECK(rep[12] == 0xAE);        // yaw LSB
    CHECK(rep[15] == 0x81);        // yaw MSB<<2 | pitchSlow
    CHECK(rep[13] == 0x7F && rep[16] == 0x7F); // roll a riposo 8063 + slow/connected
    CHECK(rep[14] == 0x7F && rep[17] == 0x7E); // pitch a riposo

    // Disattivazione: 0x55 -> 0xA400F0
    auto wrDeact = MakeAclHidOut(0x0041, 0xA2, 0x16, {0x04, 0xA4, 0x00, 0xF0, 0x01, 0x55});
    bt.HandleAclOut(wrDeact.data(), (uint32_t)wrDeact.size(), pad);
    CHECK(bt.mpMode == 0);

    // Passthrough Nunchuk (mode 5): push alternati MP / Nunchuk modificato
    pad.nunchukAccelX = 0.0f; pad.nunchukAccelY = 0.0f; pad.nunchukAccelZ = 1.0f;
    auto wrPt = MakeAclHidOut(0x0041, 0xA2, 0x16, {0x00, 0xA6, 0x00, 0xFE, 0x01, 0x05});
    bt.HandleAclOut(wrPt.data(), (uint32_t)wrPt.size(), pad);
    CHECK(bt.mpMode == 5);
    bt.aclInQueue.clear();
    bt.PushPeriodicInputReport(pad);
    CHECK((bt.aclInQueue.back()[17] & 0x02u) != 0); // MP: byte5 bit1 = 1
    bt.aclInQueue.clear();
    bt.PushPeriodicInputReport(pad);
    const auto& ptRep = bt.aclInQueue.back();
    CHECK((ptRep[17] & 0x02u) == 0);   // dati estensione: bit1 = 0
    CHECK(ptRep[14] == 0x80);          // AX>>2 (512)
    CHECK((ptRep[16] & 0x01u) == 1);   // extension connected

    // Accelerometro Nunchuk normale (mode 0): byte da nunchukAccel*
    bt.mpMode = 0;
    pad.nunchukAccelX = 0.5f; pad.nunchukAccelY = -0.5f; pad.nunchukAccelZ = 0.707f;
    bt.aclInQueue.clear();
    bt.PushPeriodicInputReport(pad);
    const auto& nRep = bt.aclInQueue.back();
    CHECK(nRep[14] == 154); // 128 + round(0.5*51)
    CHECK(nRep[15] == 102); // 128 - 26
    CHECK(nRep[16] == 164); // 128 + round(0.707*51)
    std::printf("ok: MotionPlus + Nunchuk accel\n");
}

void TestSdio() {
    const std::string path = "test_sd.img";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    DeviceSdio sd;
    sd.imagePath = path;
    CHECK(sd.Open("", 0) == 0 && sd.inserted);

    uint8_t out[16]{};
    CHECK(sd.IOCtl(0, 0x0B, nullptr, 0, out, 4) == 0); // GETSTATUS
    CHECK(Rd32(out) == (1u | 0x10000u));

    // WRITEHCR/READHCR clock control: val|2 (stable bit)
    uint8_t inb[20]{};
    Wr32(inb + 0, 0x2C);
    Wr32(inb + 16, 1);
    CHECK(sd.IOCtl(0, 0x01, inb, 20, nullptr, 0) == 0);
    uint8_t rin[4]{};
    Wr32(rin, 0x2C);
    uint8_t rout[4]{};
    CHECK(sd.IOCtl(0, 0x02, rin, 4, rout, 4) == 0 && Rd32(rout) == 3u);

    // Pattern al settore 1, poi lettura CMD18
    uint8_t pat[512];
    for (int i = 0; i < 512; ++i) pat[i] = (uint8_t)(i & 0xFF);
    CHECK(std::fseek(sd.card, 512, SEEK_SET) == 0);
    CHECK(std::fwrite(pat, 1, 512, sd.card) == 512);

    uint8_t cmd[36]{};
    uint8_t resp[16]{};
    Wr32(cmd + 0, 18);           // READ_MULTIPLE_BLOCK
    Wr32(cmd + 12, 512);         // arg = byte address (SDSC)
    Wr32(cmd + 16, 1);           // blocks
    Wr32(cmd + 20, 512);         // bsize
    uint8_t rw[512]{};
    CHECK(sd.IOCtlV(0, 7, 2, 1, {cmd, rw, resp}, {36, 512, 16}) == 0);
    CHECK(Rd32(resp) == 0x900u);
    CHECK(std::memcmp(rw, pat, 512) == 0);

    // Scrittura CMD25 al settore 2 e rilettura
    uint8_t pat2[512];
    for (int i = 0; i < 512; ++i) pat2[i] = (uint8_t)(0xFF - (i & 0xFF));
    Wr32(cmd + 0, 25);           // WRITE_MULTIPLE_BLOCK
    Wr32(cmd + 12, 1024);
    CHECK(sd.IOCtlV(0, 7, 2, 1, {cmd, pat2, resp}, {36, 512, 16}) == 0);
    Wr32(cmd + 0, 18);
    Wr32(cmd + 12, 1024);
    uint8_t rw2[512]{};
    CHECK(sd.IOCtlV(0, 7, 2, 1, {cmd, rw2, resp}, {36, 512, 16}) == 0);
    CHECK(std::memcmp(rw2, pat2, 512) == 0);

    // SEND_CSD: prima word (offset 12) = 0x000007F0 (CSDv1)
    Wr32(cmd + 0, 9);
    std::memset(resp, 0, sizeof(resp));
    CHECK(sd.IOCtlV(0, 7, 1, 1, {cmd, resp}, {36, 16}) == 0);
    CHECK(Rd32(resp + 12) == 0x000007F0u);

    // GETOCR: bit busy = 1
    CHECK(sd.IOCtl(0, 0x0C, nullptr, 0, out, 4) == 0 && (Rd32(out) & 0x80000000u) != 0);

    CHECK(sd.Close(0) == 0);
    std::filesystem::remove(path, ec);
    std::printf("ok: SDIO\n");
}

void TestNet() {
    DeviceNetIPTop net;
    uint8_t in[32]{};
    uint8_t out[64]{};

    // UDP socket + bind porta effimera su loopback
    Wr32(in + 0, 2); Wr32(in + 4, 2); Wr32(in + 8, 0);
    int32_t fdUdp = net.IOCtl(0, 15, in, 12, nullptr, 0);
    CHECK(fdUdp == 0);
    std::memset(in, 0, sizeof(in));
    Wr32(in + 0, (uint32_t)fdUdp);
    in[8] = 8; in[9] = 2; in[12] = 127; in[13] = 0; in[14] = 0; in[15] = 1;
    CHECK(net.IOCtl(0, 2, in, 16, nullptr, 0) == 0);
    std::memset(out, 0, sizeof(out));
    Wr32(in + 0, (uint32_t)fdUdp);
    CHECK(net.IOCtl(0, 7, in, 4, out, sizeof(out)) == 0);
    uint16_t port = (uint16_t)((out[2] << 8) | out[3]);
    CHECK(port != 0);

    // SENDTO verso se stesso, poi RECVFROM
    uint8_t data[5] = {'h', 'e', 'l', 'l', 'o'};
    uint8_t param[20]{};
    Wr32(param + 0, (uint32_t)fdUdp);
    Wr32(param + 8, 1); // has_destaddr
    param[12] = 8; param[13] = 2; param[14] = out[2]; param[15] = out[3];
    param[16] = 127; param[17] = 0; param[18] = 0; param[19] = 1;
    CHECK(net.IOCtlV(0, 13, 2, 0, {data, param}, {5, 20}) == 5);

    uint8_t spar[8]{};
    Wr32(spar + 0, (uint32_t)fdUdp);
    uint8_t rbuf[64]{};
    uint8_t abuf[8]{};
    int32_t r = net.IOCtlV(0, 12, 1, 2, {spar, rbuf, abuf}, {8, 64, 8});
    CHECK(r == 5 && std::memcmp(rbuf, "hello", 5) == 0);
    CHECK(abuf[1] == 2 && abuf[4] == 127);

    // INETPTON / INETNTOP
    char ipstr[] = "127.0.0.1";
    uint8_t ob[16]{};
    CHECK(net.IOCtl(0, 22, (uint8_t*)ipstr, sizeof(ipstr) - 1, ob, sizeof(ob)) == 1);
    CHECK(ob[4] == 127 && ob[7] == 1);
    uint8_t ib[16]{};
    ib[8] = 192; ib[9] = 168; ib[10] = 0; ib[11] = 7;
    char ob2[16]{};
    net.IOCtl(0, 23, ib, 12, (uint8_t*)ob2, sizeof(ob2));
    CHECK(std::string(ob2) == "192.168.0.7");

    // GETHOSTID non nullo
    CHECK(net.IOCtl(0, 16, nullptr, 0, nullptr, 0) != 0);

    // GETINTERFACEOPT link state = 1
    uint8_t gi[8]{};
    Wr32(gi + 0, 0xFFFE);
    Wr32(gi + 4, 0x1005);
    uint8_t lv[4]{};
    CHECK(net.IOCtlV(0, 28, 1, 1, {gi, lv}, {8, 4}) == 0 && Rd32(lv) == 1u);

    // GETHOSTBYNAME localhost (layout guest a 0x80002000)
    net.ioctlOutGuestAddr = 0x80002000;
    uint8_t hb[0x460]{};
    CHECK(net.IOCtl(0, 17, (const uint8_t*)"localhost", 10, hb, sizeof(hb)) == 0);
    CHECK(Rd32(hb + 0) == 0x80002000u + 0x10u);
    CHECK(hb[0x10] != 0); // h_name presente (il contenuto esatto varia per resolver/host)
    CHECK(hb[0x110] == 127 && hb[0x111] == 0 && hb[0x112] == 0 && hb[0x113] == 1); // 127.0.0.1

    // GETADDRINFO localhost
    net.ioctlvGuestAddrs = {0x80000000u, 0x80000100u, 0x80001000u};
    uint8_t abuf2[0x1000]{};
    char svc[] = "80";
    CHECK(net.IOCtlV(0, 24, 2, 1, {(uint8_t*)"localhost", (uint8_t*)svc, abuf2}, {10, 3, sizeof(abuf2)}) == 0);
    CHECK(Rd32(abuf2 + 4) != 0); // family della prima voce

    // FCNTL non-blocking, poi CLOSE e riuso fd
    std::memset(in, 0, sizeof(in));
    Wr32(in + 0, (uint32_t)fdUdp); Wr32(in + 4, 4); Wr32(in + 8, 4);
    CHECK(net.IOCtl(0, 5, in, 12, nullptr, 0) == 0);
    Wr32(in + 4, 3); Wr32(in + 8, 0);
    CHECK(net.IOCtl(0, 5, in, 12, nullptr, 0) == 4);
    Wr32(in + 0, (uint32_t)fdUdp);
    CHECK(net.IOCtl(0, 3, in, 4, nullptr, 0) == 0);
    Wr32(in + 0, 2); Wr32(in + 4, 1); Wr32(in + 8, 0);
    CHECK(net.IOCtl(0, 15, in, 12, nullptr, 0) == fdUdp);
    net.CleanSockets();
    std::printf("ok: SO sockets + KD\n");
}

void TestKd() {
    DeviceNetKd kd;
    uint8_t out[32]{};
    CHECK(kd.IOCtl(0, 0x06, nullptr, 0, out, sizeof(out)) == 0); // STARTUP_SOCKET
    CHECK(Rd32(out) == 0u);
    std::memset(out, 0, sizeof(out));
    CHECK(kd.IOCtl(0, 0x0F, nullptr, 0, out, sizeof(out)) == 0); // GENERATED_USER_ID
    uint64_t uid = ((uint64_t)Rd32(out + 4) << 32) | Rd32(out + 8);
    CHECK(uid != 0 && Rd32(out + 12) == 1u);
    CHECK(kd.IOCtl(0, 0x04, nullptr, 0, out, 12) == 0);           // GET_TIME_TRIGGERS
    uint8_t smallBuf[4]{};
    CHECK(kd.IOCtl(0, 0x04, nullptr, 0, smallBuf, 4) == -4);

    // GENERATED di nuovo: WC24_ERR_ID_GENERATED (-35), stage resta 1
    std::memset(out, 0, sizeof(out));
    CHECK(kd.IOCtl(0, 0x0F, nullptr, 0, out, sizeof(out)) == 0);
    CHECK(Rd32(out) == (uint32_t)-35 && Rd32(out + 12) == 1u);
    // REGISTER: OK (path default-ID) con out+4 azzerato, stage 2
    std::memset(out, 0, sizeof(out));
    CHECK(kd.IOCtl(0, 0x10, nullptr, 0, out, sizeof(out)) == 0);
    CHECK(Rd32(out) == 0u && Rd32(out + 4) == 0u);
    // REGISTER di nuovo: WC24_ERR_ID_REGISTERED (-36)
    CHECK(kd.IOCtl(0, 0x10, nullptr, 0, out, sizeof(out)) == 0);
    CHECK(Rd32(out) == (uint32_t)-36);
    // GENERATED dopo registrazione: -36, stage 2
    CHECK(kd.IOCtl(0, 0x0F, nullptr, 0, out, sizeof(out)) == 0);
    CHECK(Rd32(out) == (uint32_t)-36 && Rd32(out + 12) == 2u);
    // CHECK_MAIL: WC24_ERR_BROKEN (-14) nel buffer, IPC SUCCESS
    std::memset(out, 0, sizeof(out));
    CHECK(kd.IOCtl(0, 0x0A, nullptr, 0, out, sizeof(out)) == 0 && Rd32(out) == (uint32_t)-14);
    // SEND_MAIL: WC24_ERR_SERVER (-32)
    CHECK(kd.IOCtl(0, 0x0B, nullptr, 0, out, sizeof(out)) == 0 && Rd32(out) == (uint32_t)-32);
    // DOWNLOAD_NOW_EX: WC24_ERR_BROKEN (-14) senza DL list
    CHECK(kd.IOCtl(0, 0x0E, nullptr, 0, out, sizeof(out)) == 0 && Rd32(out) == (uint32_t)-14);
    // RECEIVE_MAIL: SUCCESS senza write (sentinel intatto, come Dolphin)
    out[0] = 0xAA;
    CHECK(kd.IOCtl(0, 0x0C, nullptr, 0, out, sizeof(out)) == 0 && out[0] == 0xAA);
    std::printf("ok: KD\n");
}

void TestVi() {
    auto& rt = g_Memory;
    rt.HandleMMIO_Write(0xCC002002, (1u << 8) | 1u, 2); // FMT=PAL(1), ENB=1
    CHECK(rt.viRefreshHz == 50u && rt.viBeamLines == 625u && rt.xfbHeight == 576u);
    CHECK(rt.HandleMMIO_Read(0xCC00206E, 2) == 1u); // DTV_STATUS: component collegato
    rt.HandleMMIO_Write(0xCC002002, 1u, 2);        // FMT=NTSC(0)
    CHECK(rt.viRefreshHz == 60u && rt.viBeamLines == 525u && rt.xfbHeight == 480u);
    std::printf("ok: VI\n");
}

} // namespace

void TestUsbOh0() {
    DeviceUsbOh0 oh0;
    oh0.pollKeyboard = []() -> std::array<uint8_t, 8> { return {0x02, 0, 0x04, 0x05, 0, 0, 0, 0}; };

    // GETDEVLIST (root): in0=max count, in1=interface class, out0=count, out1=entries
    uint8_t maxB = 4, clsB = 3, cntB = 0;
    uint8_t entries[32]{};
    CHECK(oh0.IOCtlV(0, 12, 2, 2, {&maxB, &clsB, &cntB, entries}, {1, 1, 1, 32}) == 0);
    CHECK(cntB == 1);
    CHECK(SysRd16(entries + 4) == VirtualUsbKeyboard::VID && SysRd16(entries + 6) == VirtualUsbKeyboard::PID);
    clsB = 8;
    cntB = 0xFF;
    CHECK(oh0.IOCtlV(0, 12, 2, 2, {&maxB, &clsB, &cntB, entries}, {1, 1, 1, 32}) == 0);
    CHECK(cntB == 0);

    // GETRHDESCA
    uint8_t rh[4]{};
    CHECK(oh0.IOCtl(0, 15, nullptr, 0, rh, 4) == 0 && Rd32(rh) == 0x02000302u);

    // Open per-device
    CHECK(oh0.Open("/dev/usb/oh0/057e/0337", 0) == 0);
    CHECK(oh0.Open("/dev/usb/oh0/1234/5678", 0) == -2);
    oh0.BindHandle(7, "/dev/usb/oh0/057e/0337");

    // CTRLMSG GET_DESCRIPTOR device (type 1)
    uint8_t rt = 0x80, rq = 6;
    uint8_t valB[2], idxB[2]{}, lenB[2];
    SysWr16(valB, 0x0100);
    SysWr16(lenB, 18);
    uint8_t desc[64]{};
    int32_t r = oh0.IOCtlV(7, 0, 5, 1, {&rt, &rq, valB, idxB, lenB, desc}, {1, 1, 2, 2, 2, 64});
    CHECK(r == 18 && desc[0] == 0x12 && desc[1] == 0x01 && desc[8] == 0x7E && desc[9] == 0x05);

    // GET_DESCRIPTOR config (type 2)
    SysWr16(valB, 0x0200);
    SysWr16(lenB, 41);
    std::memset(desc, 0, sizeof(desc));
    r = oh0.IOCtlV(7, 0, 5, 1, {&rt, &rq, valB, idxB, lenB, desc}, {1, 1, 2, 2, 2, 64});
    CHECK(r == 41 && desc[0] == 9 && desc[1] == 2);

    // INTRMSG IN (endpoint 0x81): report tastiera dal callback
    uint8_t ep = 0x81;
    uint8_t len16[2];
    SysWr16(len16, 8);
    uint8_t rep[16]{};
    r = oh0.IOCtlV(7, 2, 2, 1, {&ep, len16, rep}, {1, 2, 16});
    CHECK(r == 8 && rep[0] == 0x02 && rep[2] == 0x04 && rep[3] == 0x05);
    std::printf("ok: USB OH0\n");
}

void TestUsbHidVen() {
    DeviceUsbHid hid;
    hid.pollKeyboard = []() -> std::array<uint8_t, 8> { return {0x02, 0, 0x04, 0x05, 0, 0, 0, 0}; };
    DeviceUsbVen ven;

    uint8_t out[0x20]{};
    CHECK(hid.IOCtl(0, 0, nullptr, 0, out, sizeof(out)) == 0 && Rd32(out) == 0x50001u);
    CHECK(hid.IOCtl(0, 0, nullptr, 0, out, 4) == -4);

    uint8_t buf[0x180]{};
    CHECK(hid.IOCtl(0, 1, nullptr, 0, buf, sizeof(buf)) == 1); // GETDEVICECHANGE: 1 device
    CHECK(buf[1] == 0 && SysRd16(buf + 2) == 0x21 && SysRd16(buf + 4) == VirtualUsbKeyboard::VID &&
          SysRd16(buf + 6) == VirtualUsbKeyboard::PID && buf[10] == 0 && buf[11] == 1);
    uint8_t vbuf[0x180]{};
    CHECK(ven.IOCtl(0, 1, nullptr, 0, vbuf, sizeof(vbuf)) == 0); // VEN: nessun device vendor

    // GETDEVPARAMS (HID): descrittori BE agli offset documentati
    uint8_t pin[0x20]{};
    pin[1] = 0;
    SysWr16(pin + 2, 0x21);
    uint8_t pout[0x60]{};
    CHECK(hid.IOCtl(0, 3, pin, sizeof(pin), pout, sizeof(pout)) == 0);
    CHECK(SysRd16(pout + 36 + 8) == VirtualUsbKeyboard::VID);
    CHECK(pout[56] == 9 && pout[57] == 2);
    CHECK(pout[68 + 5] == 3);  // interface class HID
    CHECK(pout[80] == 7 && pout[80 + 2] == 0x81); // endpoint IN
    CHECK(pout[88] == 7 && pout[88 + 2] == 0x01); // endpoint OUT
    pin[8] = 1;
    CHECK(hid.IOCtl(0, 3, pin, sizeof(pin), pout, sizeof(pout)) == -4); // alt inesistente
    pin[8] = 0;
    uint8_t vout[0xC0]{};
    CHECK(ven.IOCtl(0, 3, pin, sizeof(pin), vout, sizeof(vout)) == -4); // VEN: device sconosciuto

    // CTRLMSG GET_DESCRIPTOR report (0x22) via HIDv5
    uint8_t par[0x20]{};
    SysWr16(par + 2, 0x21);
    par[8] = 0x80; par[9] = 6;
    SysWr16(par + 10, 0x2200);
    uint8_t rdesc[64]{};
    int32_t r = hid.IOCtlV(0, 18, 1, 1, {par, rdesc}, {0x20, 64});
    CHECK(r == 63 && rdesc[0] == 0x05 && rdesc[1] == 0x01);

    // INTRMSG IN via HIDv5 (par+8 == 0)
    std::memset(par + 8, 0, 4);
    uint8_t irep[8]{};
    r = hid.IOCtlV(0, 19, 1, 1, {par, irep}, {0x20, 8});
    CHECK(r == 8 && irep[0] == 0x02 && irep[2] == 0x04);
    std::printf("ok: USB HID/VEN\n");
}

void TestNcd() {
    const std::string path = "test_ncd_config.dat";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    DeviceNetNcd ncd;
    ncd.configPath = path;
    ncd.LoadConfig();
    CHECK(ncd.config.connType == 2 && ncd.config.connection[0].flags == 167);

    uint8_t cfg[DeviceNetNcd::CONFIG_SIZE]{};
    uint8_t res[8]{};
    CHECK(ncd.IOCtlV(3, 3, 0, 2, {cfg, res}, {(uint32_t)sizeof(cfg), (uint32_t)sizeof(res)}) == 0); // GETCONFIG
    CHECK(Rd32(res) == 0u && cfg[4] == 2 && cfg[8] == 167);

    uint8_t cfg2[DeviceNetNcd::CONFIG_SIZE];
    std::memcpy(cfg2, cfg, sizeof(cfg2));
    cfg2[12] = 192; cfg2[13] = 168; cfg2[14] = 1; cfg2[15] = 50;
    uint8_t res2[4]{};
    CHECK(ncd.IOCtlV(3, 4, 1, 1, {cfg2, res2}, {(uint32_t)sizeof(cfg2), 4}) == 0); // SETCONFIG
    CHECK(ncd.IOCtlV(3, 6, 1, 1, {cfg2, res2}, {(uint32_t)sizeof(cfg2), 4}) == 0); // WRITECONFIG

    DeviceNetNcd ncd2;
    ncd2.configPath = path;
    ncd2.LoadConfig();
    CHECK(ncd2.config.connection[0].ip[0] == 192 && ncd2.config.connection[0].ip[3] == 50);

    uint8_t ls[8]{};
    CHECK(ncd.IOCtlV(3, 7, 0, 1, {ls}, {8}) == 0 && Rd32(ls) == 0u && Rd32(ls + 4) == 3u); // LINK_WIRED

    uint8_t mres[4]{}, macb[8]{};
    CHECK(ncd.IOCtlV(3, 8, 0, 2, {mres, macb}, {4, 8}) == 0 && macb[0] == 0x02 && macb[5] == 0x01);

    uint8_t lockout[8]{};
    CHECK(ncd.IOCtlV(42, 1, 0, 1, {lockout}, {8}) == 0 && Rd32(lockout + 4) == 42u); // LOCK scrive fd
    uint8_t unlockIn[4]{};
    Wr32(unlockIn, 42);
    uint8_t uout[4]{};
    CHECK(ncd.IOCtlV(42, 2, 1, 1, {unlockIn, uout}, {4, 4}) == 0 && Rd32(uout) == 0u); // UNLOCK
    std::filesystem::remove(path, ec);
    std::printf("ok: NCD\n");
}

void TestMii() {
    auto def = MakeDefaultMii();
    CHECK(!IsEmptyMiiSlot(def.data()));
    CHECK(def[0x16] == 64 && def[0x17] == 64);
    CHECK(def[0x02] == 0 && def[0x03] == 'W');

    auto db = BuildRflDb({def});
    CHECK(db.size() == RFL_DB_SIZE);
    CHECK(std::memcmp(db.data(), "RNOD", 4) == 0);
    CHECK(std::memcmp(db.data() + 6, def.data(), MII_RECORD_SIZE) == 0);
    CHECK(std::memcmp(db.data() + 0x1D00, "RNHD", 4) == 0);
    uint16_t crcStored = (uint16_t)(((uint16_t)db[RFL_DB_CRC_OFFSET] << 8) | db[RFL_DB_CRC_OFFSET + 1]);
    CHECK(MiiCrc16(db.data(), RFL_DB_CRC_OFFSET) == crcStored);

    auto blocks = BuildWiimoteMiiBlocks(def);
    CHECK(std::memcmp(blocks.data(), "RNCD", 4) == 0);
    CHECK(std::memcmp(blocks.data() + 6, def.data(), MII_RECORD_SIZE) == 0);
    CHECK(((blocks[750] << 8) | blocks[751]) == MiiCrc16(blocks.data(), 750));
    CHECK(std::memcmp(blocks.data(), blocks.data() + 752, 752) == 0);

    // Seeding NAND via DeviceFileSystem in una radice temporanea
    DeviceFileSystem fs;
    fs.nandRoot = "test_nand_mii";
    std::error_code ec;
    std::filesystem::remove_all("test_nand_mii", ec);
    CHECK(fs.SeedMiiDatabase());
    std::string hp = fs.MapNandPath("/shared2/menu/FaceLib/RFL_DB.dat");
    CHECK(std::filesystem::file_size(hp, ec) == RFL_DB_SIZE && !ec);
    std::vector<uint8_t> before;
    {
        FILE* f = std::fopen(hp.c_str(), "rb");
        CHECK(f != nullptr);
        before.resize(RFL_DB_SIZE);
        CHECK(std::fread(before.data(), 1, before.size(), f) == RFL_DB_SIZE);
        std::fclose(f);
    }
    CHECK(before == db);
    CHECK(fs.SeedMiiDatabase()); // seconda volta: nessuna sovrascrittura
    {
        FILE* f = std::fopen(hp.c_str(), "rb");
        std::vector<uint8_t> after(RFL_DB_SIZE);
        CHECK(f && std::fread(after.data(), 1, after.size(), f) == RFL_DB_SIZE);
        std::fclose(f);
        CHECK(after == before);
    }
    CHECK(fs.Open("/shared2/menu/FaceLib/RFL_DB.dat", 0) == 2);
    fs.BindHandle(77, "/shared2/menu/FaceLib/RFL_DB.dat");
    uint8_t hdr[4]{};
    CHECK(fs.Read(77, hdr, 4) == 4 && std::memcmp(hdr, "RNOD", 4) == 0);
    std::filesystem::remove_all("test_nand_mii", ec);

    // Lettura Mii dalla memoria Wiimote (HID read non-registro a 0x0FCA)
    DeviceUsbBt bt;
    bt.aclConnected = true;
    bt.intrDcid = 0x0041;
    bt.intrOpen = true;
    WiiBtPadInput pad{};
    auto rd = MakeAclHidOut(0x0041, 0xA2, 0x17, {0x00, 0x00, 0x0F, 0xCA, 0x00, 0x04});
    bt.aclInQueue.clear();
    bt.HandleAclOut(rd.data(), (uint32_t)rd.size(), pad);
    CHECK(!bt.aclInQueue.empty());
    const auto& pkt = bt.aclInQueue.back();
    CHECK(pkt.size() >= 19u && pkt[15] == 'R' && pkt[16] == 'N' && pkt[17] == 'C' && pkt[18] == 'D');
    std::printf("ok: Mii DB + memoria Wiimote\n");
}

void TestViLetterbox() {
    float x, y, w, h;
    CHECK(ComputeLetterbox(1920, 1080, 16.0f / 9.0f, x, y, w, h) &&
          std::fabs(w - 1920) < 0.01f && std::fabs(h - 1080) < 0.01f && std::fabs(x) < 0.01f && std::fabs(y) < 0.01f);
    CHECK(ComputeLetterbox(1920, 1080, 4.0f / 3.0f, x, y, w, h) &&
          std::fabs(w - 1440) < 0.01f && std::fabs(x - 240) < 0.01f && std::fabs(h - 1080) < 0.01f);
    CHECK(ComputeLetterbox(800, 600, 4.0f / 3.0f, x, y, w, h) && std::fabs(w - 800) < 0.01f && std::fabs(h - 600) < 0.01f);
    CHECK(ComputeLetterbox(720, 1280, 4.0f / 3.0f, x, y, w, h) && w == 720 &&
          std::fabs(h - 540.0f) < 0.01f && std::fabs(y - 370.0f) < 0.01f);

    auto& rt = g_Memory;
    rt.HandleMMIO_Write(0xCC002002, 0x0100, 2); // PAL, NIN=0 -> interlacciato
    CHECK(rt.ViInterlaced());
    rt.HandleMMIO_Write(0xCC002002, 0x0104, 2); // NIN=1 -> progressivo
    CHECK(!rt.ViInterlaced());
    std::printf("ok: VI letterbox/interlace\n");
}

void TestViFieldAddressing() {
    auto& rt = g_Memory;
    rt.disc.isOpen = true;
    // TFBL/BFBL separati via scritture 32-bit (FBB diretto, POFF=0)
    rt.HandleMMIO_Write(0xCC00201C, 0x00040000u, 4);
    rt.HandleMMIO_Write(0xCC002024, 0x00050000u, 4);
    CHECK(rt.viTopFb == 0x40000u && rt.viBottomFb == 0x50000u && rt.FieldSeparated());

    // Interlacciato (PAL, NIN=0): i campi avanzano a meta' frame
    rt.HandleMMIO_Write(0xCC002002, 0x0100, 2);
    CHECK(rt.ViInterlaced());
    PPCContext ctx{};
    ctx.msr = 0x8000u;
    ctx.pc = 0x80004000u;
    const uint64_t seq0 = rt.viFieldSeq.load();
    rt.lastViTbTicks = GetTimeBaseTicks() - 3000000;
    rt.CheckPendingInterrupts(&ctx);
    CHECK(rt.viFieldSeq.load() == seq0 + 1 && rt.viCurrentFieldTop && rt.CurrentFieldAddress() == 0x40000u);
    CHECK(rt.GetFieldHost() == rt.GuestToHost(0x40000u, rt.XfbBytes()));
    rt.lastViTbTicks = GetTimeBaseTicks() - 3000000;
    rt.CheckPendingInterrupts(&ctx);
    CHECK(rt.viFieldSeq.load() == seq0 + 2 && !rt.viCurrentFieldTop && rt.CurrentFieldAddress() == 0x50000u);

    // Mapping righe campo
    CHECK(ViFieldRows(576) == 288 && ViFieldRows(480) == 240);
    CHECK(ViFieldSourceLine(0, true) == 0 && ViFieldSourceLine(0, false) == 1);
    CHECK(ViFieldSourceLine(3, true) == 6 && ViFieldSourceLine(3, false) == 7);

    // TFBL == BFBL: non separati (weave da singolo buffer)
    rt.HandleMMIO_Write(0xCC002024, 0x00040000u, 4);
    CHECK(!rt.FieldSeparated());
    std::printf("ok: VI field addressing\n");
}

// Presentazione dell'XFB: la conversione YUYV->RGBA non deve mai spegnere righe. Prima
// del fix il presenter riempiva di nero le righe del campo non corrente, dimezzando la
// risoluzione verticale (testo con righe mancanti e sfarfallio a 30 Hz).
void TestXfbPresentation() {
    static_assert(!XfbRefreshDue(115, 100));
    static_assert(XfbRefreshDue(116, 100));
    static_assert(XfbRefreshDue(200, 100));
    static_assert(XfbRefreshDue(4, UINT64_MAX - 11));
    auto sampleR = [](uint32_t px) -> uint32_t { return px & 0xFFu; };
    auto alphaOf = [](uint32_t px) -> uint32_t { return (px >> 24) & 0xFFu; };

    // Crominanza non neutra: RGBA ha il rosso nel byte basso, come il presenter.
    {
        const uint8_t xfb[] = {81, 90, 81, 240, 41, 240, 41, 110};
        uint32_t dst[4]{};
        CHECK(ConvertXfbToRgba(xfb, 4, 1, dst, 4, false, true,
                               XfbDeinterlace::Weave, true) == 1);
        CHECK(dst[0] == 0xFF0000FFu && dst[1] == 0xFF0000FFu);
        CHECK(dst[2] == 0xFFFF0000u && dst[3] == 0xFFFF0000u);
    }

    // 1. Coppia YUYV bianca di libogc (0xC0,0x80): limited range -> grigio 205, come Dolphin.
    {
        std::vector<uint8_t> xfb = { 0xC0, 0x80, 0xC0, 0x80, 0x10, 0x80, 0x10, 0x80 };
        std::vector<uint32_t> dst(4, 0);
        const uint32_t rows = ConvertXfbToRgba(xfb.data(), 4, 1, dst.data(), 4, false, true,
                                              XfbDeinterlace::Weave, true);
        CHECK(rows == 1);
        CHECK(sampleR(dst[0]) == 205 && sampleR(dst[1]) == 205 && alphaOf(dst[0]) == 255);
        CHECK(sampleR(dst[2]) == 0 && alphaOf(dst[2]) == 255);
    }

    // 2. Memoria non inizializzata: nero opaco (non trasparente).
    {
        std::vector<uint8_t> xfb(4, 0);
        uint32_t dst[2] = { 0x11223344u, 0x11223344u };
        ConvertXfbToRgba(xfb.data(), 2, 1, dst, 2, false, true, XfbDeinterlace::Weave, true);
        CHECK(dst[0] == 0xFF000000u && dst[1] == 0xFF000000u);
    }

    // 3. Weave (default): ogni riga di uscita viene dalla riga omonima, nessuna riga nera.
    {
        const uint32_t W = 4, H = 8;
        std::vector<uint8_t> xfb((size_t)W * H * 2, 0);
        for (uint32_t y = 0; y < H; ++y) {
            uint8_t* row = &xfb[(size_t)y * W * 2];
            const uint8_t lum = (uint8_t)(40 + y * 20);
            for (uint32_t i = 0; i < W * 2; i += 2) { row[i] = lum; row[i + 1] = 0x80; }
        }
        std::vector<uint32_t> dst((size_t)W * H, 0);
        const uint32_t rows = ConvertXfbToRgba(xfb.data(), W, H, dst.data(), W, false, true,
                                              XfbDeinterlace::Weave, true);
        CHECK(rows == H);
        for (uint32_t y = 0; y < H; ++y) {
            CHECK(sampleR(dst[y * W]) != 0);          // nessuna riga spenta
            CHECK(sampleR(dst[y * W]) == sampleR(dst[y * W + 1]));
            if (y + 1 < H) CHECK(sampleR(dst[(y + 1) * W]) > sampleR(dst[y * W]));
        }
    }

    // 4. Bob (opzionale): righe del campo corrente raddoppiate, senza righe nere.
    {
        const uint32_t W = 4, H = 8;
        std::vector<uint8_t> xfb((size_t)W * H * 2, 0);
        for (uint32_t y = 0; y < H; ++y) {
            uint8_t* row = &xfb[(size_t)y * W * 2];
            const uint8_t lum = (uint8_t)(40 + y * 20);
            for (uint32_t i = 0; i < W * 2; i += 2) { row[i] = lum; row[i + 1] = 0x80; }
        }
        auto expR = [](uint32_t srcRow) -> uint32_t {
            const int c0 = 40 + (int)srcRow * 20 - 16;
            int v = (298 * c0 + 128) >> 8;
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            return (uint32_t)v;
        };
        std::vector<uint32_t> top((size_t)W * H, 0), bot((size_t)W * H, 0);
        ConvertXfbToRgba(xfb.data(), W, H, top.data(), W, false, true, XfbDeinterlace::Bob, true);
        ConvertXfbToRgba(xfb.data(), W, H, bot.data(), W, false, true, XfbDeinterlace::Bob, false);
        for (uint32_t y = 0; y < H; y += 2) {
            CHECK(top[y * W] == top[(y + 1) * W]);
            CHECK(bot[y * W] == bot[(y + 1) * W]);
            CHECK(sampleR(top[y * W]) == expR(y));      // campo top: righe pari
            CHECK(sampleR(bot[y * W]) == expR(y + 1));  // campo bottom: righe dispari
        }
    }

    // 5. fieldMode (buffer di campo separati): solo le righe del campo corrente, dal suo buffer.
    {
        const uint32_t W = 4, H = 8;
        std::vector<uint8_t> xfb((size_t)W * H * 2, 0);
        for (uint32_t y = 0; y < H; ++y) {
            uint8_t* row = &xfb[(size_t)y * W * 2];
            const uint8_t lum = (uint8_t)(40 + y * 20);
            for (uint32_t i = 0; i < W * 2; i += 2) { row[i] = lum; row[i + 1] = 0x80; }
        }
        std::vector<uint32_t> top((size_t)W * H, 0), bot((size_t)W * H, 0);
        CHECK(ConvertXfbToRgba(xfb.data(), W, H, top.data(), W, true, true,
                               XfbDeinterlace::Weave, true) == ViFieldRows(H));
        ConvertXfbToRgba(xfb.data(), W, H, bot.data(), W, true, false, XfbDeinterlace::Weave, true);
        CHECK(sampleR(bot[0]) > sampleR(top[0])); // il campo bottom parte dalla riga 1
    }

    // 6. Larghezza dispari: l'ultimo pixel non resta nero.
    {
        std::vector<uint8_t> xfb = { 0xC0, 0x80, 0xC0, 0x80, 0xC0, 0x80 };
        uint32_t dst[3] = { 0, 0, 0 };
        ConvertXfbToRgba(xfb.data(), 3, 1, dst, 3, false, true, XfbDeinterlace::Weave, true);
        CHECK(sampleR(dst[2]) != 0 && alphaOf(dst[2]) == 255);
    }

    // 7. Parsing della modalita' di presentazione.
    bool ok = false;
    CHECK(ParseXfbDeinterlace("weave", &ok) == XfbDeinterlace::Weave && ok);
    CHECK(ParseXfbDeinterlace("0", &ok) == XfbDeinterlace::Weave && ok);
    CHECK(ParseXfbDeinterlace("BOB", &ok) == XfbDeinterlace::Bob && ok);
    CHECK(ParseXfbDeinterlace("boh", &ok) == XfbDeinterlace::Weave && !ok);
    std::printf("ok: XFB presentation (weave/bob, nessuna riga spenta)\n");
}

void TestFsNicheIoctls() {
    DeviceFileSystem fs;
    fs.nandRoot = "test_nand_fs";
    std::error_code ec;
    std::filesystem::remove_all("test_nand_fs", ec);

    auto MakeAttrBlock = [](uint8_t* b, const char* path, uint32_t uid, uint16_t gid,
                            uint8_t own, uint8_t grp, uint8_t oth, uint8_t attr) {
        std::memset(b, 0, 76);
        Wr32(b, uid);
        b[4] = (uint8_t)(gid >> 8);
        b[5] = (uint8_t)gid;
        std::strncpy(reinterpret_cast<char*>(b + 6), path, 63);
        b[70] = own; b[71] = grp; b[72] = oth; b[73] = attr;
    };

    uint8_t blk[76];
    MakeAttrBlock(blk, "/dir1", 0x1000, 0x20, 3, 1, 0, 0x80);
    CHECK(fs.IOCtl(2, 3, blk, sizeof(blk), nullptr, 0) == 0); // CREATEDIR
    CHECK(std::filesystem::is_directory("test_nand_fs/dir1", ec));

    uint8_t path64[64]{};
    std::strcpy(reinterpret_cast<char*>(path64), "/dir1");
    uint8_t out[76];
    CHECK(fs.IOCtl(2, 6, path64, 64, out, sizeof(out)) == 0); // GETATTR dagli attributi salvati
    CHECK(Rd32(out) == 0x1000u && (((uint32_t)out[4] << 8) | out[5]) == 0x20u);
    CHECK(out[70] == 3 && out[71] == 1 && out[72] == 0 && out[73] == 0x80);

    MakeAttrBlock(blk, "/dir1", 0x1000, 0x20, 2, 2, 2, 0x00);
    CHECK(fs.IOCtl(2, 5, blk, sizeof(blk), nullptr, 0) == 0); // SETATTR persiste
    CHECK(fs.IOCtl(2, 6, path64, 64, out, sizeof(out)) == 0);
    CHECK(out[70] == 2 && out[71] == 2 && out[72] == 2 && out[73] == 0x00);

    // SETFILEVERCTRL / SHUTDOWN / ioctl sconosciuto
    CHECK(fs.IOCtl(2, 10, blk, sizeof(blk), nullptr, 0) == 0);
    CHECK(fs.IOCtl(2, 13, nullptr, 0, nullptr, 0) == 0);
    CHECK(fs.IOCtl(2, 0x77, nullptr, 0, nullptr, 0) == -101);
    CHECK(fs.IOCtlV(2, 0x77, 0, 0, {}, {}) == -101);

    // CREATEFILE + GETFILESTATS
    MakeAttrBlock(blk, "/dir1/file.bin", 0, 0, 3, 3, 3, 0);
    CHECK(fs.IOCtl(2, 9, blk, sizeof(blk), nullptr, 0) == 0);
    fs.BindHandle(9, "/dir1/file.bin");
    const uint8_t data[5] = {1, 2, 3, 4, 5};
    CHECK(fs.Write(9, data, 5) == 5);
    uint8_t stats[8];
    CHECK(fs.IOCtl(9, 11, nullptr, 0, stats, sizeof(stats)) == 0);
    CHECK(Rd32(stats) == 5u && Rd32(stats + 4) == 5u); // size, posizione seek
    for (const char* nm : {"test_nand_fs/dir1/a.txt", "test_nand_fs/dir1/bb.bin"}) {
        FILE* f = std::fopen(nm, "wb");
        CHECK(f != nullptr);
        std::fputc('x', f);
        std::fclose(f);
    }

    // READDIR layout (2 in, 2 out): voci packed ordinate, conteggio in out[1]
    uint8_t dirp[64]{};
    std::strcpy(reinterpret_cast<char*>(dirp), "/dir1");
    uint8_t maxb[4];
    Wr32(maxb, 8);
    uint8_t list[13 * 8]{};
    uint8_t cntb[4]{};
    {
        std::vector<uint8_t*> ptrs{dirp, maxb, list, cntb};
        std::vector<uint32_t> lens{64, 4, 13 * 8, 4};
        CHECK(fs.IOCtlV(2, 4, 2, 2, ptrs, lens) == 0);
    }
    CHECK(Rd32(cntb) == 3u);
    CHECK(std::memcmp(list, "a.txt\0bb.bin\0file.bin\0", 22) == 0);

    // READDIR layout count-only (1 in, 1 out)
    uint8_t cntOnly[4];
    Wr32(cntOnly, 8);
    {
        std::vector<uint8_t*> ptrs{dirp, cntOnly};
        std::vector<uint32_t> lens{64, 4};
        CHECK(fs.IOCtlV(2, 4, 1, 1, ptrs, lens) == 0);
    }
    CHECK(Rd32(cntOnly) == 3u);

    // GETUSAGE
    uint8_t blocks[4]{}, inodes[4]{};
    {
        std::vector<uint8_t*> ptrs{dirp, blocks, inodes};
        std::vector<uint32_t> lens{64, 4, 4};
        CHECK(fs.IOCtlV(2, 12, 1, 2, ptrs, lens) == 0);
    }
    CHECK(Rd32(blocks) >= 1u && Rd32(inodes) >= 1u);
    std::filesystem::remove_all("test_nand_fs", ec);
    std::printf("ok: FS niche ioctls\n");
}

void TestEsViewsIoctls() {
    DiscImageReader disc;
    disc.isOpen = true;
    disc.isWiiDisc = true;
    disc.gameId = "RSPE01";
    DeviceES es;
    es.disc = &disc;
    es.nandRoot = "test_nand_es";
    std::error_code ec;
    std::filesystem::remove_all("test_nand_es", ec);

    auto Put64 = [](uint8_t* p, uint64_t v) {
        Wr32(p, (uint32_t)(v >> 32));
        Wr32(p + 4, (uint32_t)v);
    };
    auto Get64 = [](const uint8_t* p) -> uint64_t {
        return ((uint64_t)Rd32(p) << 32) | (uint64_t)Rd32(p + 4);
    };

    const uint64_t tid = 0x0001000052535045ULL; // 0x00010000 + "RSPE"

    // Ticket sintetico (0x2A4) con gli offset reali del formato
    std::vector<uint8_t> tik(0x2A4, 0);
    Put64(tik.data() + 0x1D0, 0x1122334455667788ULL); // ticket_id
    Wr32(tik.data() + 0x1D8, 0x04030201);             // device_id
    Put64(tik.data() + 0x1DC, tid);                   // title_id
    tik[0x1E4] = 0xFF; tik[0x1E5] = 0xFF;             // access_mask
    Wr32(tik.data() + 0x1E8, 0x00010002);             // permitted_title_id
    Wr32(tik.data() + 0x1EC, 0xFFFFFFFF);             // permitted_title_mask
    es.discTicket = tik;

    // TMD sintetico: header 0x1E4 + 2 record contenuto da 36 byte
    std::vector<uint8_t> tmd(0x1E4 + 36 * 2, 0);
    Put64(tmd.data() + 0x184, 0x0000000100000038ULL); // ios_id
    Put64(tmd.data() + 0x18C, tid);                   // title_id
    tmd[0x1DD] = 1;                                   // title_version = 1
    tmd[0x1DF] = 2;                                   // num_contents = 2
    Wr32(tmd.data() + 0x1E4, 1);                      // content[0].id
    tmd[0x1EB] = 1;                                   // content[0].type
    Wr32(tmd.data() + 0x1E4 + 36, 2);                 // content[1].id
    tmd[0x1E4 + 36 + 7] = 1;                          // content[1].type
    es.discTmd = tmd;

    uint8_t tin[8];
    Put64(tin, tid);

    // GETDEVICEID (IOCtlV 0x07 e forma IOCtl)
    uint8_t dev[4]{};
    { std::vector<uint8_t*> p{dev}; std::vector<uint32_t> l{4};
      CHECK(es.IOCtlV(5, 0x07, 0, 1, p, l) == 0 && Rd32(dev) == 0x04030201u); }
    CHECK(es.IOCtl(5, 0x07, nullptr, 0, dev, 4) == 0 && Rd32(dev) == 0x04030201u);

    // GETTITLEID 0x20
    uint8_t tb[8]{};
    { std::vector<uint8_t*> p{tb}; std::vector<uint32_t> l{8};
      CHECK(es.IOCtlV(5, 0x20, 0, 1, p, l) == 0 && Get64(tb) == tid); }

    // GETVIEWCNT 0x12: 1 per il titolo del disco, 0 per un titolo ignoto
    uint8_t vc[4]{};
    { std::vector<uint8_t*> p{tin, vc}; std::vector<uint32_t> l{8, 4};
      CHECK(es.IOCtlV(5, 0x12, 1, 1, p, l) == 0 && Rd32(vc) == 1u); }
    uint8_t uin[8];
    Put64(uin, 0x0001000099999999ULL);
    uint8_t vc2[4];
    std::memset(vc2, 0xFF, sizeof(vc2));
    { std::vector<uint8_t*> p{uin, vc2}; std::vector<uint32_t> l{8, 4};
      CHECK(es.IOCtlV(5, 0x12, 1, 1, p, l) == 0 && Rd32(vc2) == 0u); }

    // GETVIEWS 0x13: vista costruita dal ticket del disco
    uint8_t maxv[4];
    Wr32(maxv, 1);
    uint8_t view[0xD8]{};
    { std::vector<uint8_t*> p{tin, maxv, view}; std::vector<uint32_t> l{8, 4, 0xD8};
      CHECK(es.IOCtlV(5, 0x13, 2, 1, p, l) == 0); }
    CHECK(Get64(view + 4) == 0x1122334455667788ULL); // ticket_id
    CHECK(Rd32(view + 12) == 0x04030201u);           // device_id
    CHECK(Get64(view + 16) == tid);                  // title_id
    CHECK(view[24] == 0xFF && view[37] == 0);        // access_mask, common_key_index

    // GETTMDVIEWCNT 0x14 / GETTMDVIEWS 0x15
    uint8_t vs[4]{};
    { std::vector<uint8_t*> p{tin, vs}; std::vector<uint32_t> l{8, 4};
      CHECK(es.IOCtlV(5, 0x14, 1, 1, p, l) == 0 && Rd32(vs) == 0x7Cu); }
    uint8_t tsz[4];
    Wr32(tsz, 0x7C);
    uint8_t tview[0x7C]{};
    { std::vector<uint8_t*> p{tin, tsz, tview}; std::vector<uint32_t> l{8, 4, 0x7C};
      CHECK(es.IOCtlV(5, 0x15, 2, 1, p, l) == 0); }
    CHECK(Get64(tview + 0x0C) == tid);                    // title_id @tmd 0x18C - 0x180
    CHECK(((tview[0x58] << 8) | tview[0x59]) == 1);       // title_version
    CHECK(((tview[0x5A] << 8) | tview[0x5B]) == 2);       // num_contents
    CHECK(Rd32(tview + 0x5C) == 1u && Rd32(tview + 0x5C + 16) == 2u); // content ids

    // DIGETTMDSIZE 0x39 / DIGETTMD 0x3A (blob grezzi dal disco)
    uint8_t rawsz[4]{};
    { std::vector<uint8_t*> p{rawsz}; std::vector<uint32_t> l{4};
      CHECK(es.IOCtlV(5, 0x39, 0, 1, p, l) == 0 && Rd32(rawsz) == (uint32_t)tmd.size()); }
    uint8_t rawbuf[0x1E4 + 36 * 2]{};
    uint8_t rszin[4];
    Wr32(rszin, (uint32_t)sizeof(rawbuf));
    { std::vector<uint8_t*> p{rszin, rawbuf}; std::vector<uint32_t> l{4, (uint32_t)sizeof(rawbuf)};
      CHECK(es.IOCtlV(5, 0x3A, 1, 1, p, l) == 0); }
    CHECK(std::memcmp(rawbuf, tmd.data(), tmd.size()) == 0);

    // DIGETTMDVIEWSIZE 0x19 / DIGETTICKETVIEW 0x1B con input vuoto (contesto disco)
    uint8_t dummy = 0;
    uint8_t dvs[4]{};
    { std::vector<uint8_t*> p{&dummy, dvs}; std::vector<uint32_t> l{0, 4};
      CHECK(es.IOCtlV(5, 0x19, 1, 1, p, l) == 0 && Rd32(dvs) == 0x7Cu); }
    uint8_t dview[0xD8]{};
    { std::vector<uint8_t*> p{&dummy, dview}; std::vector<uint32_t> l{0, 0xD8};
      CHECK(es.IOCtlV(5, 0x1B, 1, 1, p, l) == 0); }
    CHECK(std::memcmp(dview, view, 0xD8) == 0);

    // GETSTOREDTMDSIZE 0x34 / GETSTOREDTMD 0x35
    uint8_t ssz[4]{};
    { std::vector<uint8_t*> p{tin, ssz}; std::vector<uint32_t> l{8, 4};
      CHECK(es.IOCtlV(5, 0x34, 1, 1, p, l) == 0 && Rd32(ssz) == (uint32_t)tmd.size()); }
    uint8_t sbuf[0x1E4 + 36 * 2]{};
    { std::vector<uint8_t*> p{tin, maxv, sbuf}; std::vector<uint32_t> l{8, 4, (uint32_t)sizeof(sbuf)};
      CHECK(es.IOCtlV(5, 0x35, 2, 1, p, l) == 0); }
    CHECK(std::memcmp(sbuf, tmd.data(), tmd.size()) == 0);

    // GETTITLECONTENTSCNT 0x10 / GETTITLECONTENTS 0x11 (dal TMD del disco)
    uint8_t cc[4]{};
    { std::vector<uint8_t*> p{tin, cc}; std::vector<uint32_t> l{8, 4};
      CHECK(es.IOCtlV(5, 0x10, 1, 1, p, l) == 0 && Rd32(cc) == 2u); }
    uint8_t cmax[4];
    Wr32(cmax, 4);
    uint8_t cids[16]{};
    { std::vector<uint8_t*> p{tin, cmax, cids}; std::vector<uint32_t> l{8, 4, 16};
      CHECK(es.IOCtlV(5, 0x11, 2, 1, p, l) == 0); }
    CHECK(Rd32(cids) == 1u && Rd32(cids + 4) == 2u);

    // GETSTOREDCONTENTCNT 0x32 da TMD in input
    uint8_t cc2[4]{};
    { std::vector<uint8_t*> p{tmd.data(), cc2};
      std::vector<uint32_t> l{(uint32_t)tmd.size(), 4};
      CHECK(es.IOCtlV(5, 0x32, 1, 1, p, l) == 0 && Rd32(cc2) == 2u); }

    // GETBOOT2VERSION 0x2E -> 4; GETCONSUMPTION 0x16 -> 0
    uint8_t b2[4]{};
    { std::vector<uint8_t*> p{b2}; std::vector<uint32_t> l{4};
      CHECK(es.IOCtlV(5, 0x2E, 0, 1, p, l) == 0 && Rd32(b2) == 4u); }
    uint8_t cons[4];
    std::memset(cons, 0xFF, sizeof(cons));
    { std::vector<uint8_t*> p{tin, cons}; std::vector<uint32_t> l{8, 4};
      CHECK(es.IOCtlV(5, 0x16, 1, 1, p, l) == 0 && Rd32(cons) == 0u); }

    // GET_TICKET_SIZE_FROM_VIEW 0x43 sulla vista ottenuta
    uint8_t tsz2[4]{};
    { std::vector<uint8_t*> p{view, tsz2}; std::vector<uint32_t> l{0xD8, 4};
      CHECK(es.IOCtlV(5, 0x43, 1, 1, p, l) == 0 && Rd32(tsz2) == 0x2A4u); }

    // GETTITLECNT/GETOWNEDTITLECNT/GETTITLES su NAND sintetica
    std::filesystem::create_directories("test_nand_es/title/00010000/41414141/content", ec);
    std::filesystem::create_directories("test_nand_es/title/00010001/42424242", ec);
    uint8_t tc[4]{};
    { std::vector<uint8_t*> p{tc}; std::vector<uint32_t> l{4};
      CHECK(es.IOCtlV(5, 0x0E, 0, 1, p, l) == 0 && Rd32(tc) == 2u); }
    uint8_t oc[4]{};
    { std::vector<uint8_t*> p{oc}; std::vector<uint32_t> l{4};
      CHECK(es.IOCtlV(5, 0x0C, 0, 1, p, l) == 0 && Rd32(oc) == 1u); }
    uint8_t tmax[4];
    Wr32(tmax, 4);
    uint8_t tlist[32]{};
    { std::vector<uint8_t*> p{tmax, tlist}; std::vector<uint32_t> l{4, 32};
      CHECK(es.IOCtlV(5, 0x0F, 1, 1, p, l) == 0); }
    CHECK(Get64(tlist) == 0x0001000041414141ULL);
    CHECK(Get64(tlist + 8) == 0x0001000142424242ULL);

    // GETTITLEDIR 0x1D dall'id in input (dopo lo scan: crea la directory dati)
    uint8_t dirbuf[64]{};
    { std::vector<uint8_t*> p{tin, dirbuf}; std::vector<uint32_t> l{8, 64};
      CHECK(es.IOCtlV(5, 0x1D, 1, 1, p, l) == 0); }
    CHECK(std::memcmp(dirbuf, "/title/00010000/52535045/data", 29) == 0);

    std::filesystem::remove_all("test_nand_es", ec);
    std::printf("ok: ES views/niche ioctls\n");
}

void TestEsContentIoctls() {
    DiscImageReader disc;
    disc.isOpen = true;
    disc.isWiiDisc = true;
    disc.gameId = "AAAA01";
    DeviceES es;
    es.disc = &disc;
    es.nandRoot = "test_nand_es3";
    std::error_code ec;
    std::filesystem::remove_all("test_nand_es3", ec);

    auto Put64 = [](uint8_t* p, uint64_t v) {
        Wr32(p, (uint32_t)(v >> 32));
        Wr32(p + 4, (uint32_t)v);
    };
    auto MakeTmd = [&](uint64_t tid, const std::vector<std::pair<uint32_t, uint64_t>>& contents) {
        std::vector<uint8_t> tmd(0x1E4 + 36 * contents.size(), 0);
        Put64(tmd.data() + 0x18C, tid);
        uint32_t num = (uint32_t)contents.size();
        tmd[0x1DE] = (uint8_t)(num >> 8);
        tmd[0x1DF] = (uint8_t)num;
        for (size_t i = 0; i < contents.size(); ++i) {
            uint8_t* rec = tmd.data() + 0x1E4 + 36 * i;
            Wr32(rec, contents[i].first);
            rec[7] = 1; // type: normale (non optional, non shared)
            Put64(rec + 8, contents[i].second);
        }
        return tmd;
    };
    auto WriteBytes = [](const std::string& path, const uint8_t* data, size_t len) {
        std::filesystem::path p(path);
        std::error_code e2;
        std::filesystem::create_directories(p.parent_path(), e2);
        FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (len) CHECK(std::fwrite(data, 1, len, f) == len);
        std::fclose(f);
    };
    auto WriteText = [&](const std::string& path, const char* txt) {
        WriteBytes(path, reinterpret_cast<const uint8_t*>(txt), std::strlen(txt));
    };

    // Titolo AAAA in NAND con due contenuti .app
    const uint64_t tidA = 0x0001000041414141ULL;
    auto tmdA = MakeTmd(tidA, {{1, 5}, {2, 3}});
    es.discTmd = tmdA; // il TMD del titolo attivo (disco) per OpenContent deterministico
    WriteBytes("test_nand_es3/title/00010000/41414141/content/title.tmd", tmdA.data(), tmdA.size());
    WriteText("test_nand_es3/title/00010000/41414141/content/00000001.app", "HELLO");
    WriteText("test_nand_es3/title/00010000/41414141/content/00000002.app", "BYE");

    uint8_t tidAb[8];
    Put64(tidAb, tidA);
    uint8_t viewD[0xD8]{};
    uint8_t idx0[4]{};
    uint8_t idx1[4];
    Wr32(idx1, 1);
    uint8_t idx5[4];
    Wr32(idx5, 5);

    // OPENCONTENT (title_id, ticket view ignorata, indice) -> cfd come ritorno IPC
    int32_t cfd = es.IOCtlV(5, 0x24, 3, 0, {tidAb, viewD, idx0}, {8, 0xD8, 4});
    CHECK(cfd == 0);
    uint8_t cfdB[4];
    Wr32(cfdB, (uint32_t)cfd);
    uint8_t buf[8]{};
    CHECK(es.IOCtlV(5, 0x0A, 1, 1, {cfdB, buf}, {4, 5}) == 5 && std::memcmp(buf, "HELLO", 5) == 0);

    // SEEKCONTENT set/cur/end
    uint8_t off1[4];
    Wr32(off1, 1);
    uint8_t mode0[4]{};
    uint8_t mode2[4];
    Wr32(mode2, 2);
    uint8_t offM1[4];
    Wr32(offM1, 0xFFFFFFFFu);
    CHECK(es.IOCtlV(5, 0x23, 3, 0, {cfdB, off1, mode0}, {4, 4, 4}) == 1);
    uint8_t buf4[4]{};
    CHECK(es.IOCtlV(5, 0x0A, 1, 1, {cfdB, buf4}, {4, 4}) == 4 && std::memcmp(buf4, "ELLO", 4) == 0);
    CHECK(es.IOCtlV(5, 0x23, 3, 0, {cfdB, offM1, mode2}, {4, 4, 4}) == 4);
    uint8_t buf1[1]{};
    CHECK(es.IOCtlV(5, 0x0A, 1, 1, {cfdB, buf1}, {4, 1}) == 1 && buf1[0] == 'O');

    // CLOSECONTENT, poi lettura su handle chiuso -> ES_EINVAL
    CHECK(es.IOCtlV(5, 0x0B, 1, 0, {cfdB}, {4}) == 0);
    CHECK(es.IOCtlV(5, 0x0A, 1, 1, {cfdB, buf}, {4, 5}) == -1017);

    // Errori: indice fuori range, titolo senza TMD
    CHECK(es.IOCtlV(5, 0x24, 3, 0, {tidAb, viewD, idx5}, {8, 0xD8, 4}) == -1017);
    uint8_t tidU[8];
    Put64(tidU, 0x0001000099999999ULL);
    CHECK(es.IOCtlV(5, 0x24, 3, 0, {tidU, viewD, idx0}, {8, 0xD8, 4}) == -106);

    // OPEN_ACTIVE_TITLE_CONTENT sul titolo del disco, poi LAUNCH + GETTITLEID
    int32_t cfd2 = es.IOCtlV(5, 0x09, 1, 0, {idx1}, {4});
    CHECK(cfd2 == 0);
    uint8_t cfd2B[4];
    Wr32(cfd2B, (uint32_t)cfd2);
    uint8_t buf3[3]{};
    CHECK(es.IOCtlV(5, 0x0A, 1, 1, {cfd2B, buf3}, {4, 3}) == 3 && std::memcmp(buf3, "BYE", 3) == 0);
    CHECK(es.IOCtlV(5, 0x0B, 1, 0, {cfd2B}, {4}) == 0);
    CHECK(es.IOCtlV(5, 0x08, 2, 0, {tidAb, viewD}, {8, 0xD8}) == 0); // LAUNCH
    uint8_t tb[8]{};
    CHECK(es.IOCtlV(5, 0x20, 0, 1, {tb}, {8}) == 0);
    CHECK((((uint64_t)Rd32(tb) << 32) | Rd32(tb + 4)) == tidA);

    // ---- Importazione minima del titolo XXXX ----
    const uint64_t tidX = 0x0001000058585858ULL;
    auto tmdX = MakeTmd(tidX, {{7, 4}});
    std::vector<uint8_t> tikX(0x2A4, 0);
    Put64(tikX.data() + 0x1D0, 0xAABBCCDDEEFF0011ULL); // ticket_id
    Put64(tikX.data() + 0x1DC, tidX);                   // title_id
    uint8_t tidXb[8];
    Put64(tidXb, tidX);
    uint8_t certD[4]{};
    uint8_t viewX[0xD8]{};

    // ADDTICKET -> content/title.tik in NAND
    CHECK(es.IOCtlV(5, 0x01, 3, 0, {tikX.data(), certD, certD}, {(uint32_t)tikX.size(), 4, 4}) == 0);
    CHECK(std::filesystem::exists("test_nand_es3/title/00010000/58585858/content/title.tik", ec));
    // ADDTMD -> contesto
    CHECK(es.IOCtlV(5, 0x2B, 1, 0, {tmdX.data()}, {(uint32_t)tmdX.size()}) == 0);
    // ADDTITLESTART -> staging /import con title.tmd
    CHECK(es.IOCtlV(5, 0x02, 4, 0, {tmdX.data(), certD, viewX, certD}, {(uint32_t)tmdX.size(), 4, 0xD8, 4}) == 0);
    CHECK(std::filesystem::exists("test_nand_es3/import/00010000/58585858/content/title.tmd", ec));
    // ADDCONTENTSTART/DATA/FINISH (id=7, "ABCD")
    uint8_t cid7[4];
    Wr32(cid7, 7);
    CHECK(es.IOCtlV(5, 0x03, 2, 0, {tidXb, cid7}, {8, 4}) == 0);
    uint8_t fdD[4]{};
    uint8_t data4[4] = {'A', 'B', 'C', 'D'};
    CHECK(es.IOCtlV(5, 0x04, 2, 0, {fdD, data4}, {4, 4}) == 0);
    CHECK(es.IOCtlV(5, 0x05, 1, 0, {fdD}, {4}) == 0);
    {
        uint8_t rb[4]{};
        FILE* f = std::fopen("test_nand_es3/import/00010000/58585858/content/00000007.app", "rb");
        CHECK(f != nullptr);
        CHECK(std::fread(rb, 1, 4, f) == 4);
        std::fclose(f);
        CHECK(std::memcmp(rb, "ABCD", 4) == 0);
    }
    // ADDTITLEFINISH: staging fuso in /title (ticket preservato)
    CHECK(es.IOCtlV(5, 0x06, 0, 0, {}, {}) == 0);
    CHECK(std::filesystem::exists("test_nand_es3/title/00010000/58585858/content/00000007.app", ec));
    CHECK(std::filesystem::exists("test_nand_es3/title/00010000/58585858/content/title.tmd", ec));
    CHECK(std::filesystem::exists("test_nand_es3/title/00010000/58585858/content/title.tik", ec));
    CHECK(!std::filesystem::exists("test_nand_es3/import/00010000/58585858", ec));

    // Conteggio contenuti dal TMD installato (file .app in NAND)
    uint8_t cc[4]{};
    CHECK(es.IOCtlV(5, 0x10, 1, 1, {tidXb, cc}, {8, 4}) == 0 && Rd32(cc) == 1u);
    uint8_t vc[4]{};
    CHECK(es.IOCtlV(5, 0x12, 1, 1, {tidXb, vc}, {8, 4}) == 0 && Rd32(vc) == 1u);

    // DELETETICKET con la vista del ticket importato
    uint8_t viewB[0xD8]{};
    Put64(viewB + 4, 0xAABBCCDDEEFF0011ULL);
    Put64(viewB + 16, tidX);
    CHECK(es.IOCtlV(5, 0x18, 1, 0, {viewB}, {0xD8}) == 0);
    CHECK(!std::filesystem::exists("test_nand_es3/title/00010000/58585858/content/title.tik", ec));

    // DELETE_CONTENT (title_id, content_id)
    CHECK(es.IOCtlV(5, 0x3E, 2, 0, {tidXb, cid7}, {8, 4}) == 0);
    CHECK(!std::filesystem::exists("test_nand_es3/title/00010000/58585858/content/00000007.app", ec));

    // ---- ADDTITLECANCEL ----
    const uint64_t tidY = 0x0001000059595959ULL;
    auto tmdY = MakeTmd(tidY, {{9, 2}});
    std::vector<uint8_t> tikY(0x2A4, 0);
    Put64(tikY.data() + 0x1DC, tidY);
    uint8_t tidYb[8];
    Put64(tidYb, tidY);
    CHECK(es.IOCtlV(5, 0x01, 1, 0, {tikY.data()}, {(uint32_t)tikY.size()}) == 0);
    CHECK(es.IOCtlV(5, 0x02, 4, 0, {tmdY.data(), certD, viewX, certD}, {(uint32_t)tmdY.size(), 4, 0xD8, 4}) == 0);
    uint8_t cid9[4];
    Wr32(cid9, 9);
    CHECK(es.IOCtlV(5, 0x03, 2, 0, {tidYb, cid9}, {8, 4}) == 0);
    CHECK(es.IOCtlV(5, 0x2F, 0, 0, {}, {}) == -1017); // contenuto in corso: cancel rifiutato
    uint8_t data2[2] = {'Z', 'Z'};
    CHECK(es.IOCtlV(5, 0x04, 2, 0, {fdD, data2}, {4, 2}) == 0);
    CHECK(es.IOCtlV(5, 0x05, 1, 0, {fdD}, {4}) == 0);
    CHECK(es.IOCtlV(5, 0x2F, 0, 0, {}, {}) == 0);
    CHECK(!std::filesystem::exists("test_nand_es3/import/00010000/59595959", ec));

    // ---- DELETETITLECONTENT / DELETETITLE sul titolo AAAA ----
    CHECK(es.IOCtlV(5, 0x22, 1, 0, {tidAb}, {8}) == 0);
    CHECK(!std::filesystem::exists("test_nand_es3/title/00010000/41414141/content/00000001.app", ec));
    CHECK(std::filesystem::exists("test_nand_es3/title/00010000/41414141/content/title.tmd", ec));
    CHECK(es.IOCtlV(5, 0x17, 1, 0, {tidAb}, {8}) == 0);
    CHECK(!std::filesystem::exists("test_nand_es3/title/00010000/41414141", ec));
    uint8_t tc[4]{};
    CHECK(es.IOCtlV(5, 0x0E, 0, 1, {tc}, {4}) == 0 && Rd32(tc) == 2u); // restano XXXX e YYYY (ticket)

    std::filesystem::remove_all("test_nand_es3", ec);
    std::printf("ok: ES content streams + import\n");
}

int main() {
    TestMotionPlus();
    TestSdio();
    TestNet();
    TestKd();
    TestVi();
    TestUsbOh0();
    TestUsbHidVen();
    TestNcd();
    TestMii();
    TestViLetterbox();
    TestViFieldAddressing();
    TestXfbPresentation();
    TestFsNicheIoctls();
    TestEsViewsIoctls();
    TestEsContentIoctls();
    std::printf("ALL SYSTEM-IOS TESTS PASSED\n");
    return 0;
}
