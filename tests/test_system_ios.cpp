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
    std::printf("ALL SYSTEM-IOS TESTS PASSED\n");
    return 0;
}
