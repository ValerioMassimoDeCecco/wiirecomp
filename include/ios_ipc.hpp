#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <string>
#include <unordered_map>
#include <deque>
#include <memory>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#ifndef _WIN32
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#endif
#include "wii_types.hpp"
#include "wbfs_reader.hpp"
#include "mii_data.hpp"

namespace WiiPort {

enum class IOSCommand : uint32_t {
    Open   = 1,
    Close  = 2,
    Read   = 3,
    Write  = 4,
    Seek   = 5,
    IOCtl  = 6,
    IOCtlV = 7
};

struct IOVector {
    uint32_t data;
    uint32_t len;
};

#pragma pack(push, 1)
struct IPCRequest {
    uint32_t cmd;
    int32_t  ret;
    int32_t  fd;

    union {
        struct {
            uint32_t path;
            uint32_t mode;
        } open;

        struct {
            uint32_t data;
            uint32_t len;
        } read_write;

        struct {
            int32_t offset;
            int32_t origin;
        } seek;

        struct {
            uint32_t ioctl;
            uint32_t in_buf;
            uint32_t in_len;
            uint32_t out_buf;
            uint32_t out_len;
        } ioctl;

        struct {
            uint32_t ioctl;
            uint32_t in_count;
            uint32_t out_count;
            uint32_t vec_ptr;
        } ioctlv;
    };
    uint8_t padding[0x40 - 28];
};
#pragma pack(pop)

class IOSDevice {
public:
    virtual ~IOSDevice() = default;
    virtual int32_t Open(const std::string& path, uint32_t mode) = 0;
    virtual int32_t Close(int32_t fd) = 0;
    virtual int32_t Read(int32_t fd, uint8_t* dest, uint32_t len) = 0;
    virtual int32_t Write(int32_t fd, const uint8_t* src, uint32_t len) = 0;
    virtual int32_t Seek(int32_t fd, int32_t offset, int32_t origin) = 0;
    virtual int32_t IOCtl(int32_t fd, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) = 0;
    virtual int32_t IOCtlV(int32_t fd, uint32_t cmd, uint32_t inCount, uint32_t outCount, const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) = 0;
    virtual void BindHandle(int32_t /*fd*/, const std::string& /*path*/) {}

    // Indirizzi guest e memoria dell'ultima richiesta (settati da IOSIPCServer prima della dispatch):
    // servono ai device che devono scrivere puntatori guest nei buffer (es. SO addrinfo/hostent).
    std::vector<uint32_t> ioctlvGuestAddrs;
    uint32_t ioctlInGuestAddr = 0;
    uint32_t ioctlOutGuestAddr = 0;
    uint8_t* guestMem1 = nullptr;
    size_t guestMem1Size = 0;
    uint8_t* guestMem2 = nullptr;
    size_t guestMem2Size = 0;

    uint8_t* TranslateGuest(uint32_t addr, size_t len) const {
        if (addr == 0) return nullptr;
        uint8_t top1 = (addr >> 24) & 0xF8;
        if (top1 == 0x00 || top1 == 0x80 || top1 == 0xC0 || top1 == 0xE0) {
            uint32_t off = guestMem1Size ? (addr & (uint32_t)(guestMem1Size - 1)) : addr;
            return (guestMem1 && off + len <= guestMem1Size) ? (guestMem1 + off) : nullptr;
        }
        uint8_t top2 = (addr >> 24) & 0xFC;
        if (top2 == 0x10 || top2 == 0x90 || top2 == 0xD0) {
            uint32_t off = guestMem2Size ? (addr & (uint32_t)(guestMem2Size - 1)) : addr;
            return (guestMem2 && off + len <= guestMem2Size) ? (guestMem2 + off) : nullptr;
        }
        return nullptr;
    }
};

/// Driver reale per /dev/di collegato a DiscImageReader (WBFS / ISO Wii).
class DeviceDiscInterface : public IOSDevice {
public:
    DiscImageReader* disc = nullptr;
    uint32_t lastError = 0;
    uint64_t openedPartOffset = 0;

    static inline uint32_t BE32(const uint8_t* p) {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    }
    static inline void PutBE32(uint8_t* p, uint32_t v) {
        p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
    }

    int32_t Open(const std::string&, uint32_t) override { return 1; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t* dest, uint32_t len) override {
        if (dest && len > 0) std::memset(dest, 0, len);
        return (int32_t)len;
    }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t offset, int32_t) override { return offset; }

    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        if (out && outLen > 0) std::memset(out, 0, outLen);
        if (!disc || !disc->isOpen) {
            if (cmd == 0x12 && out && outLen >= 4) PutBE32(out, 0);
            return 0;
        }
        switch (cmd) {
            case 0x12: { // Inquiry
                if (out && outLen >= 16) {
                    PutBE32(out + 0, 0x00000002u);
                    PutBE32(out + 4, 0x20060526u);
                    PutBE32(out + 8, 0x41000000u);
                }
                return 1;
            }
            case 0x70: { // DVDLowReadDiskID
                if (out && outLen > 0 && !disc->bootAndBi2.empty()) {
                    uint32_t n = std::min<uint32_t>(outLen, 0x20u);
                    std::memcpy(out, disc->bootAndBi2.data(), n);
                }
                return 1;
            }
            case 0x71: { // DVDLowRead (decrittato dentro partizione DATA)
                if (in && inLen >= 12 && out && outLen > 0) {
                    uint32_t rdLen = BE32(in + 4);
                    uint64_t rdOff = (uint64_t)BE32(in + 8) << 2;
                    uint32_t n = std::min<uint32_t>(rdLen, outLen);
                    disc->ReadPartition(rdOff, out, n);
                }
                return 1;
            }
            case 0x8D: { // DVDLowUnencryptedRead (offset disco fisico)
                if (in && inLen >= 12 && out && outLen > 0) {
                    uint32_t rdLen = BE32(in + 4);
                    uint64_t rdOff = (uint64_t)BE32(in + 8) << 2;
                    uint32_t n = std::min<uint32_t>(rdLen, outLen);
                    disc->ReadDisc(rdOff, out, n);
                }
                return 1;
            }
            case 0x88: // DVDLowGetCoverRegister -> 0x02 = disc present, cover closed
            case 0x7A: { // DVDLowGetStatusRegister
                if (out && outLen >= 4) PutBE32(out, (cmd == 0x88) ? 0x00000002u : 0x00000000u);
                return 1;
            }
            case 0xE0: { // DVDLowRequestError
                if (out && outLen >= 4) PutBE32(out, lastError);
                lastError = 0;
                return 1;
            }
            case 0x86: // DVDLowReset
            case 0x8A: // WaitForCoverClose
            case 0x89: // ClearCoverInterrupt
            case 0x8C: // ClosePartition
            case 0x8E: // EnableDvdVideo
            case 0x95: // SetSpinupFlag / StopMotor
            case 0x96: // Seek
            case 0xE3: // AudioBufferConfig
                return 1;
            default:
                return 1;
        }
    }

    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        for (uint32_t i = inCount; i < inCount + outCount && i < ptrs.size(); ++i) {
            if (ptrs[i] && lens[i] > 0) std::memset(ptrs[i], 0, lens[i]);
        }
        if (!disc || !disc->isOpen) return 0;
        if (cmd == 0x8B) { // DVDLowOpenPartition
            uint64_t reqPartOff = disc->dataPartOffset;
            if (inCount >= 1 && ptrs.size() >= 1 && ptrs[0] && lens[0] >= 8) {
                reqPartOff = (uint64_t)BE32(ptrs[0] + 4) << 2;
            }
            openedPartOffset = reqPartOff;
            // Se outVec[0] riceve il TMD, leggiamolo direttamente dalla partizione!
            if (outCount >= 1 && ptrs.size() > inCount && ptrs[inCount] && lens[inCount] >= 0x1E4) {
                uint8_t tik[0x2C0] = {};
                if (disc->ReadDisc(reqPartOff, tik, sizeof(tik))) {
                    uint32_t tmdSz  = BE32(tik + 0x2A4);
                    uint64_t tmdOff = (uint64_t)BE32(tik + 0x2A8) << 2;
                    uint32_t n = std::min<uint32_t>(tmdSz, lens[inCount]);
                    if (n > 0) disc->ReadDisc(reqPartOff + tmdOff, ptrs[inCount], n);
                }
            }
            return 1;
        }
        return 1;
    }
};

/// File /shared2/sys/SYSCONF autentico in formato SCv0 (16:9, Italiano, 60Hz/480p, BT paired).
class DeviceSysconfFile : public IOSDevice {
    std::vector<uint8_t> data;
    std::unordered_map<int32_t, uint32_t> pos;

    struct SCItem {
        uint8_t type; // 1=bigarray, 2=smallarray, 3=byte, 4=short, 5=long, 7=bool
        std::string name;
        std::vector<uint8_t> val;
    };

    void BuildSysconf() {
        std::vector<SCItem> items;
        auto AddByte = [&](const char* n, uint8_t v) { items.push_back({ 3, n, { v } }); };
        auto AddBool = [&](const char* n, bool v) { items.push_back({ 7, n, { (uint8_t)(v ? 1 : 0) } }); };
        auto AddBE32 = [&](const char* n, uint32_t v) {
            items.push_back({ 5, n, { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v } });
        };

        AddByte("IPL.AR",   1);          // 16:9 Widescreen
        AddByte("IPL.LNG",  5);          // Italiano (5)
        AddByte("IPL.PGS",  1);          // Progressive Scan 480p
        AddByte("IPL.E60",  1);          // PAL 60Hz (EuRGB60)
        AddByte("IPL.SND",  1);          // Stereo
        AddBE32("IPL.CB",   0);          // Counter bias
        AddByte("IPL.SSV",  0);          // Screensaver off
        AddByte("BT.BAR",   1);          // Sensor Bar Top
        AddBE32("BT.SENS",  3);          // IR sensitivity = 3
        AddByte("BT.SPKV",  64);         // Speaker volume
        AddByte("BT.MOT",   1);          // Rumble on

        // BT.DINF (small array: 1 byte count + 10 * 70 byte BD_ADDR/Name records -> len-1 stored as type+len)
        // Formato SYSCONF: type = 1 -> big array (2B len-1), type = 2 -> small array (1B len-1)
        std::vector<uint8_t> btDinf(1 + 16 * 70, 0);
        btDinf[0] = 1; // 1 Wiimote accoppiato
        btDinf[1 + 0] = 0x00; btDinf[1 + 1] = 0x17; btDinf[1 + 2] = 0xAB; btDinf[1 + 5] = 0x01;
        const char* wName = "Nintendo RVL-CNT-01";
        std::memcpy(&btDinf[1 + 6], wName, std::strlen(wName));
        items.push_back({ 1, "BT.DINF", std::move(btDinf) });

        // BT.CDIF (big array: 1 byte num_guests + 6 * (6+64+16=86) byte guest records = 517 byte).
        // Senza questa voce CONF_GetPadGuestDevices fallisce e WPAD_Init (tuxedo) esce con BADCONF
        // prima di BTE_Init, lasciando WPAD_Probe/WPAD_Data non inizializzati.
        std::vector<uint8_t> btCdif(1 + 6 * 86, 0);
        items.push_back({ 1, "BT.CDIF", std::move(btCdif) });

        // IPL.SADR (small array region info: Italy country code = 0x53)
        std::vector<uint8_t> sadr(16, 0);
        sadr[0] = 83; // Italy
        items.push_back({ 2, "IPL.SADR", std::move(sadr) });

        data.assign(0x4000, 0);
        data[0] = 'S'; data[1] = 'C'; data[2] = 'v'; data[3] = '0';
        uint16_t count = (uint16_t)items.size();
        data[4] = (uint8_t)(count >> 8);
        data[5] = (uint8_t)(count & 0xFF);

        uint32_t cursor = 6 + (count + 1) * 2;
        for (uint16_t i = 0; i < count; ++i) {
            const auto& it = items[i];
            uint16_t off = (uint16_t)cursor;
            data[6 + i * 2]     = (uint8_t)(off >> 8);
            data[6 + i * 2 + 1] = (uint8_t)(off & 0xFF);

            uint8_t nLenM1 = (uint8_t)(it.name.size() - 1);
            data[cursor++] = (uint8_t)((it.type << 5) | (nLenM1 & 0x1F));
            std::memcpy(&data[cursor], it.name.data(), it.name.size());
            cursor += (uint32_t)it.name.size();

            if (it.type == 1) {
                uint16_t lenM1 = (uint16_t)(it.val.size() - 1);
                data[cursor++] = (uint8_t)(lenM1 >> 8);
                data[cursor++] = (uint8_t)(lenM1 & 0xFF);
            } else if (it.type == 2) {
                data[cursor++] = (uint8_t)(it.val.size() - 1);
            }
            if (!it.val.empty() && cursor + it.val.size() < 0x3FFCu) {
                std::memcpy(&data[cursor], it.val.data(), it.val.size());
                cursor += (uint32_t)it.val.size();
            }
        }
        uint16_t endOff = (uint16_t)cursor;
        data[6 + count * 2]     = (uint8_t)(endOff >> 8);
        data[6 + count * 2 + 1] = (uint8_t)(endOff & 0xFF);

        data[0x3FFC] = 'S'; data[0x3FFD] = 'C'; data[0x3FFE] = 'e'; data[0x3FFF] = 'd';
    }

public:
    DeviceSysconfFile() { BuildSysconf(); }
    int32_t Open(const std::string&, uint32_t) override { return 4; }
    int32_t Close(int32_t fd) override { pos.erase(fd); return 0; }
    int32_t Read(int32_t fd, uint8_t* dest, uint32_t len) override {
        uint32_t cur = pos[fd];
        uint32_t avail = (cur < data.size()) ? (uint32_t)(data.size() - cur) : 0;
        uint32_t n = (len < avail) ? len : avail;
        if (dest && n > 0) std::memcpy(dest, data.data() + cur, n);
        pos[fd] = cur + n;
        return (int32_t)n;
    }
    int32_t Write(int32_t, const uint8_t*, uint32_t len) override { return (int32_t)len; }
    int32_t Seek(int32_t fd, int32_t offset, int32_t origin) override {
        int64_t np = (origin == 0) ? offset : (origin == 1) ? ((int64_t)pos[fd] + offset) : ((int64_t)data.size() + offset);
        if (np < 0) np = 0;
        if (np > (int64_t)data.size()) np = (int64_t)data.size();
        pos[fd] = (uint32_t)np;
        return (int32_t)np;
    }
    int32_t IOCtl(int32_t fd, uint32_t cmd, const uint8_t*, uint32_t, uint8_t* out, uint32_t outLen) override {
        if (cmd == 11 && out && outLen >= 8) { // ISFS_IOCTL_GETFILESTATS
            uint32_t* o = reinterpret_cast<uint32_t*>(out);
            o[0] = WII_BYTESWAP32((uint32_t)data.size());
            o[1] = WII_BYTESWAP32(pos[fd]);
        }
        return 0;
    }
    int32_t IOCtlV(int32_t, uint32_t, uint32_t, uint32_t, const std::vector<uint8_t*>&, const std::vector<uint32_t>&) override { return 0; }
};

/// File virtuale /title/00000001/00000002/data/setting.txt (obbligatorio su RVL_SDK SCInit per regione/video).
class DeviceSettingFile : public IOSDevice {
    std::vector<uint8_t> data;
    std::unordered_map<int32_t, uint32_t> pos;

    void BuildSetting() {
        const char* plain =
            "AREA=EUR\r\n"
            "MODEL=RVL-001(EUR)\r\n"
            "DVD=0\r\n"
            "MPCH=0x7FFE\r\n"
            "CODE=LEH\r\n"
            "SERNO=123456789\r\n"
            "VIDEO=PAL\r\n"
            "GAME=EU\r\n";
        data.assign(256, 0);
        uint32_t key = 0x73B5DBFAu;
        size_t len = std::strlen(plain);
        for (size_t i = 0; i < len && i < 256; ++i) {
            data[i] = (uint8_t)plain[i] ^ (uint8_t)(key & 0xFFu);
            key = (key << 1) | (key >> 31);
        }
    }
public:
    DeviceSettingFile() { BuildSetting(); }
    int32_t Open(const std::string&, uint32_t) override { return 5; }
    int32_t Close(int32_t fd) override { pos.erase(fd); return 0; }
    int32_t Read(int32_t fd, uint8_t* dest, uint32_t len) override {
        uint32_t cur = pos[fd];
        uint32_t avail = (cur < data.size()) ? (uint32_t)(data.size() - cur) : 0;
        uint32_t n = (len < avail) ? len : avail;
        if (dest && n > 0) std::memcpy(dest, data.data() + cur, n);
        pos[fd] = cur + n;
        return (int32_t)n;
    }
    int32_t Write(int32_t, const uint8_t*, uint32_t len) override { return (int32_t)len; }
    int32_t Seek(int32_t fd, int32_t offset, int32_t origin) override {
        int64_t np = (origin == 0) ? offset : (origin == 1) ? ((int64_t)pos[fd] + offset) : ((int64_t)data.size() + offset);
        if (np < 0) np = 0;
        if (np > (int64_t)data.size()) np = (int64_t)data.size();
        pos[fd] = (uint32_t)np;
        return (int32_t)np;
    }
    int32_t IOCtl(int32_t fd, uint32_t cmd, const uint8_t*, uint32_t, uint8_t* out, uint32_t outLen) override {
        if (cmd == 11 && out && outLen >= 8) {
            uint32_t* o = reinterpret_cast<uint32_t*>(out);
            o[0] = WII_BYTESWAP32((uint32_t)data.size());
            o[1] = WII_BYTESWAP32(pos[fd]);
        }
        return 0;
    }
    int32_t IOCtlV(int32_t, uint32_t, uint32_t, uint32_t, const std::vector<uint8_t*>&, const std::vector<uint32_t>&) override { return 0; }
};

enum WiiExtType : uint8_t {
    WII_EXT_NONE    = 0,
    WII_EXT_NUNCHUK = 1,
    WII_EXT_CLASSIC = 2
};

namespace WiiClassicBtn {
    constexpr uint16_t RIGHT = 0x0080u;
    constexpr uint16_t DOWN  = 0x0040u;
    constexpr uint16_t L     = 0x0020u;
    constexpr uint16_t MINUS = 0x0010u;
    constexpr uint16_t HOME  = 0x0008u;
    constexpr uint16_t PLUS  = 0x0004u;
    constexpr uint16_t R     = 0x0002u;
    constexpr uint16_t ZL    = 0x8000u;
    constexpr uint16_t B     = 0x4000u;
    constexpr uint16_t Y     = 0x2000u;
    constexpr uint16_t A     = 0x1000u;
    constexpr uint16_t X     = 0x0800u;
    constexpr uint16_t ZR    = 0x0400u;
    constexpr uint16_t LEFT  = 0x0200u;
    constexpr uint16_t UP    = 0x0100u;
}

/// Stato snapshot di un Wiimote + estensione (Nunchuk o Classic Controller) per il device USB BT virtuale.
struct WiiBtPadInput {
    uint16_t buttons = 0; // Bitmask Wiimote standard (DPad, +, Home, -, A, B, 1, 2)
    float irX = 0.5f;
    float irY = 0.5f;
    float nunchukX = 0.0f;
    float nunchukY = 0.0f;
    bool nunchukC = false;
    bool nunchukZ = false;
    float accelX = 0.0f;
    float accelY = 0.0f;
    float accelZ = 1.0f;
    float gyroPitch = 0.0f; // MotionPlus, deg/s
    float gyroYaw = 0.0f;
    float gyroRoll = 0.0f;
    float nunchukAccelX = 0.0f;
    float nunchukAccelY = 0.0f;
    float nunchukAccelZ = 1.0f;
    float ccLeftX = 0.0f;
    float ccLeftY = 0.0f;
    float ccRightX = 0.0f;
    float ccRightY = 0.0f;
    float ccTrigL = 0.0f;
    float ccTrigR = 0.0f;
    uint16_t ccButtons = 0;
};

/// Emulatore /dev/usb/oh1/57e/305 (Broadcom BCM2045 HCI + L2CAP + Wii Remote HID + Nunchuk).
class DeviceUsbBt : public IOSDevice {
public:
    struct PendingUsbReq {
        uint32_t reqAddr = 0;
        uint32_t outGuestAddr = 0;
        uint32_t outLen = 0;
    };

    std::deque<PendingUsbReq> pendingIntr;
    std::deque<PendingUsbReq> pendingAcl;
    std::deque<std::vector<uint8_t>> hciEventQueue;
    std::deque<std::vector<uint8_t>> aclInQueue;
    std::vector<std::string> debugLogs;

    uint8_t pairedMac[6] = { 0x01, 0x00, 0x00, 0xAB, 0x17, 0x00 }; // LE wire for 00:17:AB:00:00:01
    uint16_t connHandle = 0x0100;
    uint8_t scanEnable = 0;
    bool connRequested = false;
    bool aclConnected = false;
    uint16_t ctrlScid = 0x0040;
    uint16_t ctrlDcid = 0;
    uint16_t intrScid = 0x0041;
    uint16_t intrDcid = 0;
    bool ctrlOpen = false;
    bool ctrlHostCfg = false;
    bool ctrlDevCfg = false;
    bool intrOpen = false;
    bool intrHostCfg = false;
    bool intrDevCfg = false;
    bool l2capCtlReqSent = false;
    bool l2capIntrReqSent = false;
    WiiExtType extType = WII_EXT_NUNCHUK;
    bool HasExtension() const { return extType != WII_EXT_NONE; }
    void SetExtension(WiiExtType t) {
        extType = t;
        extCryptoEnabled = false;
        extCryptoReady = false;
        extKeyMask = 0;
        mpMode = 0;
        mpPtToggle = false;
    }
    // MotionPlus: 0 = assente/disattivato, 4 = attivo, 5 = passthrough Nunchuk, 7 = passthrough Classic
    uint8_t mpMode = 0;
    bool mpInit55 = false;
    bool mpPtToggle = false;
    bool extCryptoEnabled = false;
    bool extCryptoReady = false;
    uint8_t extKey[16]{};
    uint16_t extKeyMask = 0;
    uint8_t extFt[8]{};
    uint8_t extSb[8]{};

    static inline uint8_t ExtRor8(uint8_t v, uint8_t s) {
        s &= 7;
        return s ? (uint8_t)((v >> s) | (v << (8 - s))) : v;
    }

    static bool TryDeriveExtKeys(const uint8_t key16[16], uint8_t ft[8], uint8_t sb[8]) {
        static constexpr uint8_t kExtAnsTbl[7][6] = {
            {0xA8,0x77,0xA6,0xE0,0xF7,0x43},
            {0x5A,0x35,0x85,0xE2,0x72,0x97},
            {0x8F,0xB7,0x1A,0x62,0x87,0x38},
            {0x0D,0x67,0xC7,0xBE,0x4F,0x3E},
            {0x20,0x76,0x37,0x8F,0x68,0xB7},
            {0xA9,0x26,0x3F,0x2B,0x10,0xE3},
            {0x30,0x7E,0x90,0x0E,0x85,0x0A}
        };
        static constexpr uint8_t kExtSboxes[9][256] = {
            {
                0x70,0x51,0x03,0x86,0x40,0x0D,0x4F,0xEB,0x3E,0xCC,0xD1,0x87,0x35,0xBD,0xF5,0x0B,
                0x5E,0xD0,0xF8,0xF2,0xD5,0xE2,0x6C,0x31,0x0C,0xAD,0xFC,0x21,0xC3,0x78,0xC1,0x06,
                0xC2,0x4C,0x55,0xE6,0x4A,0x34,0x48,0x11,0x1E,0xDA,0xE7,0x1A,0x84,0xA0,0x96,0xA7,
                0xE3,0x7F,0xAF,0x63,0x9C,0xFA,0x23,0x5B,0x79,0xC8,0x9E,0xBA,0xB2,0xC9,0x22,0x12,
                0x4B,0xB3,0xA1,0xB6,0x32,0x49,0xA2,0xE1,0x89,0x39,0x10,0x66,0xC5,0x07,0x8F,0x54,
                0xEA,0x91,0xCA,0x3F,0xF9,0x19,0xF0,0xD7,0x46,0xBC,0x28,0x1B,0x61,0xE8,0x2F,0x6A,
                0xAE,0x9D,0xF6,0x4E,0x09,0x14,0x77,0x4D,0xDB,0x1F,0x2E,0x7B,0x7C,0xF1,0x43,0xA3,
                0x00,0xB8,0x13,0x8C,0x85,0xB9,0x29,0x75,0x88,0xFD,0xD2,0x56,0x1C,0x50,0x97,0x41,
                0xE5,0x3B,0x60,0xB5,0xC0,0x64,0xEE,0x98,0xD6,0x2D,0x25,0xA4,0xAA,0xCD,0x7D,0xA8,
                0x83,0xC6,0xAB,0xBE,0x44,0x99,0x26,0x3C,0xCE,0x9F,0xBF,0xD3,0xCB,0x76,0x7A,0x7E,
                0x82,0x01,0x8A,0x9A,0x80,0x1D,0x0E,0xB0,0x5C,0xD4,0x38,0x62,0xF4,0x30,0xE0,0x8E,
                0x53,0xB7,0x02,0x57,0xAC,0xA6,0x52,0x0A,0x6D,0x92,0x65,0x17,0x24,0x33,0x45,0x72,
                0x74,0xB1,0xB4,0xF7,0x5D,0xED,0x2C,0xFF,0x47,0x37,0x5A,0x90,0xBB,0xDF,0x2A,0x16,
                0x59,0x95,0xD9,0xC4,0x27,0x67,0x73,0xC7,0x68,0xFE,0xA5,0xDD,0x6B,0x5F,0x93,0xD8,
                0xEC,0x05,0x3A,0x8D,0x6E,0xFB,0x3D,0xA9,0x69,0x36,0xF3,0x94,0xDE,0xEF,0x15,0x6F,
                0x8B,0x9B,0x08,0x0F,0xDC,0x81,0x18,0x20,0x04,0xE4,0x71,0xCF,0xE9,0x2B,0x42,0x58
            },
            {
                0x01,0xA0,0xA9,0x62,0xD6,0x3F,0x85,0xA7,0xB6,0xD4,0xFA,0x15,0x66,0x17,0x09,0xBD,
                0x5D,0x14,0x34,0x26,0x59,0x72,0x91,0x54,0x06,0x4F,0xF8,0xB0,0x5B,0x74,0x93,0x99,
                0x8C,0xF2,0x45,0xCD,0xEA,0x4E,0xAD,0x10,0x4A,0xE5,0xCA,0xEE,0xDF,0xC6,0x6F,0x9F,
                0x88,0x8E,0x02,0xCC,0x08,0xA8,0x77,0x94,0x6D,0x21,0xB1,0x28,0xE4,0x39,0x79,0x96,
                0x60,0x71,0x81,0x16,0x2E,0xE6,0x78,0xB9,0xC4,0x46,0x9A,0x42,0xAE,0xB7,0x7C,0x43,
                0xB3,0x22,0x1A,0x86,0xC2,0x32,0x3D,0x2D,0x9C,0xD2,0x29,0xE9,0x63,0x9B,0xD1,0x31,
                0x38,0x5E,0x1E,0x36,0x41,0xBB,0x03,0x18,0x2B,0x3E,0xBF,0x68,0x61,0xFC,0x52,0xC0,
                0xDE,0xE0,0x0A,0x58,0x13,0x5A,0x00,0xBE,0x1C,0x90,0x0E,0x53,0x12,0xFD,0xE2,0x6E,
                0xBA,0xCE,0x24,0x27,0x44,0x7F,0x87,0xA3,0xA1,0xD5,0x50,0x40,0xE3,0xF9,0x83,0xF7,
                0xC7,0xA2,0x35,0xC8,0xDB,0x19,0xAB,0x2F,0x11,0x25,0xED,0x33,0x9E,0x55,0xE1,0x48,
                0xAF,0x73,0x84,0xDA,0x2A,0xAA,0x51,0xEB,0x9D,0x95,0xB2,0xCB,0xE7,0x70,0x80,0xFE,
                0x4C,0x65,0x04,0xEF,0xC5,0xF1,0xC3,0x3A,0xB4,0xF5,0x5F,0x23,0x89,0xDD,0x30,0xA5,
                0x8B,0xD3,0xF6,0xDC,0x4D,0x64,0xD7,0xF0,0x8F,0xEC,0x56,0x37,0x5C,0xA4,0x0D,0x07,
                0x76,0x8A,0x2C,0x0B,0xB5,0xD8,0xC1,0x1F,0xE8,0x3B,0xF4,0x4B,0x1B,0x47,0x6C,0x49,
                0x67,0x7B,0x92,0xCF,0x75,0x7E,0x20,0xD9,0x7D,0x3C,0x97,0x7A,0xD0,0x05,0x6B,0x0F,
                0x1D,0xFB,0x82,0x98,0x57,0x8D,0xF3,0x6A,0xBC,0xAC,0xC9,0xA6,0xFF,0xB8,0x69,0x0C
            },
            {
                0x4C,0x4D,0x72,0x07,0x5A,0x49,0x33,0x8D,0xA2,0xAB,0x46,0x3D,0x63,0x0D,0xA0,0x97,
                0xFF,0xF0,0xF5,0xFA,0xC0,0xE9,0xDB,0x62,0xE4,0xE1,0x74,0x43,0xDC,0x86,0x18,0x29,
                0x37,0xF4,0x06,0xE2,0xED,0x6F,0x90,0x48,0x1E,0x2D,0x1D,0xEA,0x73,0x94,0x54,0xDF,
                0x25,0xF6,0x47,0x27,0xD9,0x11,0x77,0xC9,0x84,0x1C,0x5B,0x5C,0x51,0x81,0xA6,0x22,
                0x3E,0x24,0x96,0xC8,0x8A,0xEC,0x82,0x7C,0x09,0xB8,0x45,0x4A,0x57,0xBB,0x2F,0x50,
                0x75,0x8E,0x61,0x70,0x8C,0x6C,0xAF,0xD0,0xFD,0xB4,0x1B,0xAE,0xDE,0xFE,0x3B,0xB5,
                0x36,0xBD,0x55,0x01,0x0E,0x9C,0x41,0x56,0x5F,0xB3,0x26,0x03,0x83,0xBA,0x13,0x4B,
                0xCA,0xC5,0x0A,0xF8,0x60,0xA5,0xB9,0xC7,0xC3,0x98,0x32,0xFB,0x12,0xF9,0xA7,0x92,
                0xAA,0x68,0xF3,0x78,0x7E,0x05,0x20,0x21,0x02,0xE8,0xBF,0xF2,0xB0,0x59,0x8F,0xD2,
                0xCB,0x87,0x65,0x15,0xF1,0x1A,0xB2,0x30,0xAD,0xEE,0x58,0xA3,0x8B,0x66,0x1F,0x2C,
                0xD7,0x5D,0x19,0x85,0xA8,0xE6,0xD3,0x6B,0xA1,0x0C,0x91,0x93,0x6A,0x5E,0x0B,0x79,
                0xE3,0xDD,0x00,0x4F,0x3C,0x89,0x6E,0x71,0x69,0xA9,0xAC,0x40,0xE5,0x99,0x28,0xC6,
                0x31,0x4E,0x7A,0xCD,0x08,0x9E,0x7D,0xEF,0x17,0xFC,0x88,0xD8,0xA4,0x6D,0x44,0x95,
                0xD1,0xB7,0xD4,0x9B,0xBE,0x2A,0x34,0x64,0x2B,0xCF,0x2E,0xEB,0x38,0xCE,0x23,0xE0,
                0x3A,0x3F,0xF7,0x7B,0x9F,0x10,0x53,0xBC,0x52,0x67,0x16,0xE7,0x80,0x76,0x04,0xC4,
                0xB6,0xC1,0xC2,0x7F,0x9A,0xDA,0xD5,0x39,0x42,0x14,0x9D,0xB1,0x0F,0x35,0xD6,0xCC
            },
            {
                0xB9,0xDA,0x38,0x0C,0xA2,0x9C,0x09,0x1F,0x06,0xB1,0xB6,0xFD,0x1A,0x69,0x23,0x30,
                0xC4,0xDE,0x01,0xD1,0xF4,0x58,0x29,0x37,0x1C,0x7D,0xD5,0xBF,0xFF,0xBD,0xC8,0xC9,
                0xCF,0x65,0xBE,0x7B,0x78,0x97,0x98,0x67,0x08,0xB3,0x26,0x57,0xF7,0xFA,0x40,0xAD,
                0x8E,0x75,0xA6,0x7C,0xDB,0x91,0x8B,0x51,0x99,0xD4,0x17,0x7A,0x90,0x8D,0xCE,0x63,
                0xCB,0x4E,0xA0,0xAB,0x18,0x3A,0x5B,0x50,0x7F,0x21,0x74,0xC1,0xBB,0xB8,0xB7,0xBA,
                0x0B,0x35,0x95,0x31,0x59,0x9A,0x4D,0x04,0x07,0x1E,0x5A,0x76,0x13,0xF3,0x71,0x83,
                0xF0,0x86,0x03,0xA8,0x39,0x42,0xAA,0x28,0xE6,0xE4,0xD8,0x5D,0xD3,0xD0,0x6E,0x6F,
                0x96,0xFB,0x5E,0xBC,0x56,0xC2,0x5F,0x85,0x9B,0xE7,0xAF,0xD2,0x3B,0x84,0x6A,0xA7,
                0x53,0xC5,0x44,0x49,0xA5,0xF9,0x36,0x72,0x3D,0x2C,0xD9,0x1B,0xA1,0xF5,0x4F,0x93,
                0x9D,0x68,0x47,0x41,0x16,0xCA,0x2A,0x4C,0xA3,0x87,0xD6,0xE5,0x19,0x2E,0x77,0x15,
                0x6D,0x70,0xC0,0xDF,0xB2,0x00,0x46,0xED,0xC6,0x6C,0x43,0x60,0x92,0x2D,0xA9,0x22,
                0x45,0x8F,0x34,0x55,0xAE,0xA4,0x0A,0x66,0x32,0xE0,0xDC,0x02,0xAC,0xE8,0x20,0x8C,
                0x89,0x62,0x4A,0xFE,0xEE,0xC3,0xE3,0x3C,0xF1,0x79,0x05,0xE9,0xF6,0x27,0x33,0xCC,
                0xF2,0x9E,0x11,0x81,0x7E,0x80,0x10,0x8A,0x82,0x9F,0x48,0x0D,0xD7,0xB4,0xFC,0x2F,
                0xB5,0xC7,0xDD,0x88,0x14,0x6B,0x2B,0x54,0xEA,0x1D,0x94,0x5C,0xB0,0xEF,0x12,0x24,
                0xCD,0xEB,0xE1,0xE2,0x64,0x73,0x3F,0x0E,0x52,0x61,0x25,0x3E,0xF8,0x0F,0x4B,0xEC
            },
            {
                0xC0,0x00,0x30,0xF6,0x02,0x49,0x3D,0x10,0x6E,0x20,0xC9,0xA6,0x2F,0xFE,0x2C,0x2B,
                0x75,0x2E,0x45,0x26,0xAB,0x48,0xA9,0x80,0xFC,0x04,0xCC,0xD3,0xB5,0xBA,0xA3,0x38,
                0x31,0x7D,0x01,0xD9,0xA7,0x7B,0x96,0xB6,0x63,0x69,0x4E,0xF7,0xDE,0xE0,0x78,0xCA,
                0x50,0xAA,0x41,0x91,0x65,0x88,0xE4,0x21,0x85,0xDA,0x3A,0x27,0xBE,0x1C,0x3E,0x42,
                0x5E,0x17,0x52,0x7F,0x1F,0x89,0x24,0x6F,0x8F,0x5C,0x67,0x74,0x0E,0x12,0x87,0x8D,
                0xE9,0x34,0xED,0x73,0xC4,0xF8,0x61,0x5B,0x05,0xDF,0x59,0x4C,0x97,0x79,0x83,0x18,
                0xA4,0x55,0x95,0xEB,0xBD,0x53,0xF5,0xF1,0x57,0x66,0x46,0x9F,0xB2,0x81,0x09,0x51,
                0x86,0x22,0x16,0xDD,0x23,0x93,0x76,0x29,0xC2,0xD7,0x1D,0xD4,0xBF,0x36,0x3F,0xEA,
                0x4B,0x11,0x32,0xB9,0x62,0x54,0x60,0xD6,0x6D,0x43,0x9A,0x0D,0x92,0x9C,0xB0,0xEF,
                0x58,0x6C,0x9D,0x77,0x2D,0x70,0xFA,0xF3,0xB3,0x0B,0xE2,0x40,0x7E,0xF4,0x8A,0xE5,
                0x8C,0x3C,0x56,0x71,0xD1,0x64,0xE1,0x82,0x0A,0xCB,0x13,0x15,0x90,0xEC,0x03,0x99,
                0xAF,0x14,0x5D,0x0F,0x33,0x4A,0x94,0xA5,0xA8,0x35,0x1B,0xE3,0x6A,0xC6,0x28,0xFF,
                0x4D,0xE7,0x25,0x84,0xAC,0x08,0xAE,0xC5,0xA2,0x2A,0xB8,0x37,0x0C,0x7A,0xA0,0xC3,
                0xCE,0xAD,0x06,0x1A,0x9E,0x8B,0xFB,0xD5,0xF0,0xC1,0x1E,0xD0,0xB4,0x9B,0xB1,0x44,
                0xF2,0x47,0xC7,0x68,0xCF,0x72,0xBB,0x4F,0x5A,0xF9,0xDC,0x6B,0xDB,0xD2,0xE8,0x7C,
                0xC8,0xEE,0x98,0xA1,0xE6,0xD8,0x39,0x07,0x5F,0xFD,0x8E,0x19,0xB7,0x3B,0xBC,0xCD
            },
            {
                0x7C,0xE3,0x81,0x73,0xB2,0x11,0xBF,0x6F,0x20,0x98,0xFE,0x75,0x96,0xEF,0x6C,0xDA,
                0x50,0xE1,0x09,0x72,0x54,0x45,0xBA,0x34,0x80,0x5B,0xED,0x3E,0x53,0x2C,0x87,0xA4,
                0x57,0xF3,0x33,0x3F,0x3C,0xB7,0x67,0xB4,0xA3,0x25,0x60,0x4F,0x07,0x6B,0x1B,0x47,
                0x15,0x0F,0xE4,0x0A,0xEA,0xD1,0x32,0x78,0x36,0x49,0x8D,0x4B,0xD2,0xBC,0xA5,0xDC,
                0x1D,0x0D,0x4D,0xCD,0x9A,0x82,0x5F,0xFC,0x94,0x65,0xBE,0xE2,0xF4,0xC9,0x1E,0x44,
                0xCB,0x9E,0x0C,0x64,0x71,0x26,0x63,0xB3,0x14,0xE8,0x40,0x70,0x8A,0x0E,0x19,0x42,
                0x6D,0xAC,0x88,0x10,0x5C,0xDF,0x41,0xA9,0xAD,0xE5,0xFB,0x74,0xCC,0xD5,0x06,0x8E,
                0x59,0x86,0xCE,0x1F,0x3D,0x76,0xE0,0x8F,0xB9,0x77,0x27,0x7B,0xA6,0xD8,0x29,0xD3,
                0xEC,0xB8,0x13,0xF7,0xFA,0xC3,0x51,0x6A,0xDE,0x4A,0x5A,0xEB,0xC2,0x8B,0x23,0x48,
                0x92,0xCF,0x62,0xA8,0x99,0xF8,0xD0,0x2E,0x85,0x61,0x43,0xC8,0xBD,0xF0,0x05,0x93,
                0xCA,0x4E,0xF1,0x7D,0x30,0xFD,0xC4,0x69,0x66,0x2F,0x08,0xB1,0x52,0xF9,0x21,0xE6,
                0x7A,0x2B,0xDD,0x39,0x84,0xFF,0xC0,0x91,0xD6,0x37,0xD4,0x7F,0x2D,0x9B,0x5D,0xA1,
                0x3B,0x6E,0xB5,0xC5,0x46,0x04,0xF5,0x90,0xEE,0x7E,0x83,0x1C,0x03,0x56,0xB6,0xAA,
                0x00,0x17,0x01,0x35,0x55,0x79,0x0B,0x12,0xBB,0x1A,0x31,0xE7,0x02,0x28,0x16,0xC1,
                0xF6,0xA2,0xDB,0x18,0x9C,0x89,0x68,0x38,0x97,0xAB,0xC7,0x2A,0xD7,0x3A,0xF2,0xC6,
                0x24,0x4C,0xB0,0x58,0xA0,0x22,0x5E,0x9D,0xD9,0xA7,0xE9,0xAE,0xAF,0x8C,0x95,0x9F
            },
            {
                0x28,0xB7,0x20,0xD7,0xB0,0x30,0xC3,0x09,0x19,0xC0,0x67,0xD6,0x00,0x3C,0x7E,0xE7,
                0xE9,0xF4,0x08,0x5A,0xF8,0xB8,0x2E,0x05,0xA6,0x25,0x9E,0x5C,0xD8,0x15,0x0D,0xE1,
                0xF6,0x11,0x54,0x6B,0xCD,0x21,0x46,0x66,0x5E,0x84,0xAD,0x06,0x38,0x29,0x44,0xC5,
                0xA2,0xCE,0xF1,0xAA,0xC1,0x40,0x71,0x86,0xB5,0xEF,0xFC,0x36,0xA8,0xCB,0x0A,0x48,
                0x27,0x45,0x64,0xA3,0xAF,0x8C,0xB2,0xC6,0x9F,0x07,0x89,0xDC,0x17,0xD3,0x49,0x79,
                0xFB,0xFE,0x1D,0xD0,0xB9,0x88,0x43,0x52,0xBC,0x01,0x78,0x2B,0x7D,0x94,0xC7,0x0E,
                0xDE,0xA5,0xD5,0x9B,0xCC,0xF7,0x61,0x7A,0xC2,0x74,0x81,0x39,0x03,0xAB,0x96,0xA0,
                0x37,0xBD,0x2D,0x72,0x75,0x3F,0xC9,0xD4,0x8E,0x6F,0xF9,0x8D,0xED,0x62,0xDB,0x1C,
                0xDF,0x04,0xAC,0x1B,0x6C,0x14,0x4B,0x63,0xF0,0xBF,0xB4,0x82,0xEC,0x7B,0x1A,0x59,
                0x92,0xD2,0x10,0x60,0xB6,0x3D,0x5F,0xE6,0x80,0x6E,0x70,0xC4,0xF2,0x35,0xD9,0x7C,
                0xEE,0xE5,0x41,0xA4,0x5B,0x50,0xDD,0xBB,0x4C,0xF3,0x1F,0x9D,0x5D,0x57,0x55,0x51,
                0x97,0xE3,0x58,0x42,0x4D,0x9C,0x73,0xBA,0xC8,0x77,0x31,0x69,0x26,0xAE,0xEA,0x8A,
                0xDA,0x22,0xB3,0x87,0x56,0xFA,0x93,0x0B,0x34,0x16,0x33,0xE8,0xE4,0x53,0xBE,0xA9,
                0xB1,0x3A,0x3E,0xF5,0x90,0x6A,0xCF,0x3B,0x12,0xFD,0x8F,0x9A,0xA7,0x47,0x91,0x99,
                0xEB,0x0F,0x24,0xFF,0x23,0x18,0x85,0x4E,0x7F,0x0C,0xE0,0xA1,0xE2,0xD1,0x2C,0x2A,
                0x4A,0x02,0x4F,0x1E,0x95,0x68,0x8B,0x98,0x83,0x6D,0x76,0xCA,0x65,0x32,0x13,0x2F
            },
            {
                0xC3,0x82,0x9A,0xA4,0xBA,0x81,0x60,0x37,0x34,0x35,0xFC,0x80,0xA8,0x51,0x65,0x67,
                0xED,0x30,0x5F,0x10,0xD3,0x4A,0x27,0x2F,0x13,0xB9,0x2A,0xD2,0xCC,0xE1,0xEF,0xAE,
                0xEB,0xBE,0xF4,0xBD,0xCF,0x43,0xB3,0xC5,0x88,0x84,0xB7,0xDD,0x39,0x40,0xCE,0x48,
                0x6D,0x9B,0x72,0x61,0x7E,0xE7,0xA1,0x4E,0x53,0x2E,0x77,0x3B,0xE2,0xC9,0x36,0x22,
                0x1B,0x6E,0x73,0xB1,0x03,0xB2,0x4C,0x87,0xA9,0xD4,0x4D,0x0F,0xD8,0x15,0x6C,0xAA,
                0x18,0xF6,0x49,0x57,0x5D,0xFB,0x7A,0x14,0x94,0x63,0xA0,0x11,0xB0,0x9E,0xDE,0x05,
                0x46,0xC8,0xEE,0x47,0xDB,0xDC,0x24,0x89,0x9C,0x91,0x97,0x29,0xE9,0x7B,0xC1,0x07,
                0x1E,0xB8,0xFD,0xFE,0xAC,0xC6,0x62,0x98,0x4F,0xF1,0x79,0xE0,0xE8,0x6B,0x78,0x56,
                0xB6,0x8D,0x04,0x50,0x86,0xCA,0x6F,0x20,0xE6,0xEA,0xE5,0x76,0x17,0x1C,0x74,0x7F,
                0xBC,0x0D,0x2C,0x85,0xF7,0x66,0x96,0xE4,0x8B,0x75,0x3F,0x4B,0xD9,0x38,0xAF,0x7C,
                0xDA,0x0B,0x83,0x2D,0x31,0x32,0xA2,0xF5,0x1D,0x59,0x41,0x45,0xBF,0x3C,0x1F,0xF8,
                0xF9,0x8A,0xD0,0x16,0x25,0x69,0x12,0x99,0x9D,0x21,0x95,0xAB,0x01,0xA6,0xD7,0xB5,
                0xC0,0x7D,0xFF,0x58,0x0E,0x3A,0x92,0xD1,0x55,0xE3,0x08,0x9F,0xD6,0x3E,0x52,0x8E,
                0xFA,0xA3,0xC7,0x02,0xCD,0xDF,0x8F,0x64,0x19,0x8C,0xF3,0xA7,0x0C,0x5E,0x0A,0x6A,
                0x09,0xF0,0x93,0x5B,0x42,0xC2,0x06,0x23,0xEC,0x71,0xAD,0xB4,0xCB,0xBB,0x70,0x28,
                0xD5,0x1A,0x5C,0x33,0x68,0x5A,0x00,0x44,0x90,0xA5,0xC4,0x26,0x3D,0x2B,0xF2,0x54
            },
            {
                0x96,0xAD,0xDA,0x1F,0xED,0x33,0xE1,0x81,0x69,0x08,0x0D,0x0A,0xDB,0x35,0x77,0x9A,
                0x64,0xD1,0xFC,0x78,0xAA,0x1B,0xD0,0x67,0xA0,0xDD,0xFA,0x6C,0x63,0x71,0x05,0x84,
                0x17,0x6A,0x89,0x4F,0x66,0x7F,0xC6,0x50,0x55,0x92,0x6F,0xBD,0xE7,0xD2,0x40,0x72,
                0x8D,0xBB,0xEC,0x06,0x42,0x8A,0xE4,0x88,0x9D,0x7E,0x7A,0x82,0x27,0x13,0x41,0x1A,
                0xAF,0xC8,0xA4,0x76,0xB4,0xC2,0xFE,0x6D,0x1C,0xD9,0x61,0x30,0xB3,0x7C,0xEA,0xF7,
                0x29,0x0F,0xF2,0x3B,0x51,0xC1,0xDE,0x5F,0xE5,0x2A,0x2F,0x99,0x0B,0x5D,0xA3,0x2B,
                0x4A,0xAB,0x95,0xA5,0xD3,0x58,0x56,0xEE,0x28,0x31,0x00,0xCC,0x15,0x46,0xCA,0xE6,
                0x86,0x38,0x3C,0x65,0xF5,0xE3,0x9F,0xD6,0x5B,0x09,0x49,0x83,0x70,0x2D,0x53,0xA9,
                0x7D,0xE2,0xC4,0xAC,0x8E,0x5E,0xB8,0x25,0xF4,0xB9,0x57,0xF3,0xF1,0x68,0x47,0xB2,
                0xA2,0x59,0x20,0xCE,0x34,0x79,0x5C,0x90,0x0E,0x1E,0xBE,0xD5,0x22,0x23,0xB1,0xC9,
                0x18,0x62,0x16,0x2E,0x91,0x3E,0x07,0x8F,0xD8,0x3F,0x93,0x3D,0xD4,0x9B,0xDF,0x85,
                0x21,0xFB,0x11,0x74,0x97,0xC7,0xD7,0xDC,0x4C,0x19,0x45,0x98,0xE9,0x43,0x02,0x4B,
                0xBC,0xC3,0x04,0x9C,0x6B,0xF0,0x75,0x52,0xA7,0x26,0xF6,0xC5,0xBA,0xCF,0xB0,0xB7,
                0xAE,0x5A,0xA1,0xBF,0x03,0x8B,0x80,0x12,0x6E,0x0C,0xEB,0xF9,0xC0,0x44,0x24,0xEF,
                0x10,0xF8,0xA8,0x8C,0xE8,0x7B,0xFF,0x9E,0x2C,0xCD,0x60,0x36,0x87,0xB5,0x94,0xA6,
                0x54,0x73,0x3A,0x14,0x4E,0x01,0x1D,0xB6,0xFD,0x37,0x48,0x4D,0x39,0xCB,0xE0,0x32
            }
        };
        const uint8_t k0 = key16[9], k1 = key16[8], k2 = key16[7], k3 = key16[6], k4 = key16[5];
        const uint8_t k5 = key16[4], k6 = key16[3], k7 = key16[2], k8 = key16[1], k9 = key16[0];
        const uint8_t* S0 = kExtSboxes[0];
        const uint8_t s_k0 = S0[k0], s_k1 = S0[k1], s_k2 = S0[k2], s_k3 = S0[k3], s_k4 = S0[k4];
        const uint8_t s_k5 = S0[k5], s_k6 = S0[k6], s_k7 = S0[k7], s_k8 = S0[k8], s_k9 = S0[k9];

        for (int idx = 0; idx < 7; ++idx) {
            const uint8_t* A = kExtAnsTbl[idx];
            const uint8_t* S1 = kExtSboxes[idx + 1];
            const uint8_t* S2 = kExtSboxes[idx + 2];

            uint8_t u_b = (uint8_t)(s_k4 ^ (uint8_t)(ExtRor8((uint8_t)(A[0] ^ s_k5), s_k2) - s_k9));
            uint8_t u_e = (uint8_t)(s_k7 ^ (uint8_t)(ExtRor8((uint8_t)(A[1] ^ s_k1), s_k0) - s_k5));
            uint8_t u_d = (uint8_t)(s_k0 ^ (uint8_t)(ExtRor8((uint8_t)(A[2] ^ s_k6), s_k8) - s_k2));
            uint8_t u_c = (uint8_t)(s_k2 ^ (uint8_t)(ExtRor8((uint8_t)(A[3] ^ s_k4), s_k7) - s_k3));
            uint8_t u_b2 = (uint8_t)(s_k4 ^ (uint8_t)(ExtRor8((uint8_t)(A[4] ^ s_k1), s_k6) - s_k3));
            uint8_t u_a = (uint8_t)(s_k9 ^ (uint8_t)(ExtRor8((uint8_t)(A[5] ^ s_k7), s_k8) - s_k5));

            if (u_a != key16[10] || u_b2 != key16[11] || u_c != key16[12] ||
                u_d != key16[13] || u_e != key16[14] || u_b != key16[15]) {
                continue;
            }
            ft[0] = S1[u_b2] ^ S2[k3];
            ft[1] = S1[u_d]  ^ S2[k5];
            ft[2] = S1[u_a]  ^ S2[k7];
            ft[3] = S1[u_b]  ^ S2[k2];
            ft[4] = S1[u_e]  ^ S2[k4];
            ft[5] = S1[u_c]  ^ S2[k9];
            ft[6] = S1[k0]   ^ S2[k6];
            ft[7] = S1[k1]   ^ S2[k8];

            sb[0] = S1[u_b]  ^ S2[k1];
            sb[1] = S1[u_a]  ^ S2[k4];
            sb[2] = S1[u_c]  ^ S2[k0];
            sb[3] = S1[u_d]  ^ S2[k9];
            sb[4] = S1[u_b2] ^ S2[k7];
            sb[5] = S1[u_e]  ^ S2[k8];
            sb[6] = S1[k3]   ^ S2[k5];
            sb[7] = S1[k2]   ^ S2[k6];
            return true;
        }
        return false;
    }

    inline uint8_t EncryptExtByte(uint8_t plain, uint32_t offset) const {
        if (!extCryptoEnabled || !extCryptoReady) return plain;
        uint8_t idx = (uint8_t)(offset & 7u);
        return (uint8_t)(((plain - extFt[idx]) & 0xFFu) ^ extSb[idx]);
    }
    uint8_t reportMode = 0x35;
    uint8_t l2capSigId = 1;
    uint64_t lastHidTick = 0;
    int btLogCount = 0;
    uint64_t aclReportsDelivered = 0;
    uint64_t periodicPushes = 0;
    uint64_t stateLogTick = 0;
    uint64_t lastLinkAttemptTick = 0;
    bool sessionStarted = false;
    std::atomic<uint8_t> playerLeds{0};
    std::atomic<bool> rumbleActive{false};

    // Wiimote built-in speaker (HID 0x14 enable, 0x18 stream, 0x19 mute, regs 0xA20001..0xA2000A)
    bool spkEnabled = false;
    bool spkMuted = false;
    uint8_t spkFormat = 0x00;      // 0x00 = 4-bit Yamaha ADPCM, 0x40 = signed 8-bit PCM
    uint16_t spkRateDiv = 0x07D0;  // 12,000,000 / 2000 = 6000 Hz
    uint8_t spkVolume = 0x40;
    int32_t spkPredictor = 0;
    int32_t spkStep = 127;
    uint8_t spkRegs[10]{};
    uint64_t speakerPacketsReceived = 0;
    std::function<void(const int16_t* samples, size_t count, uint32_t sampleRate)> onSpeakerSamples;

    // Blocchi Mii nella memoria del Wiimote (0x0FCA, due blocchi da 752 byte),
    // persistiti sul primo blocco nel file host "mii.bin" (come Dolphin).
    std::array<uint8_t, WIIMOTE_MII_BLOCKS_SIZE> miiBlocks{};
    DeviceUsbBt() { LoadMiiBlocks(); }
    void LoadMiiBlocks() {
        FILE* f = std::fopen("mii.bin", "rb");
        if (f) {
            size_t got = std::fread(miiBlocks.data(), 1, WIIMOTE_MII_BLOCK_SIZE, f);
            std::fclose(f);
            if (got == WIIMOTE_MII_BLOCK_SIZE) {
                std::memcpy(miiBlocks.data() + WIIMOTE_MII_BLOCK_SIZE, miiBlocks.data(), WIIMOTE_MII_BLOCK_SIZE);
                return;
            }
        }
        miiBlocks = BuildWiimoteMiiBlocks(MakeDefaultMii());
        PersistMiiBlocks();
    }
    void PersistMiiBlocks() {
        FILE* f = std::fopen("mii.bin", "wb");
        if (!f) return;
        std::fwrite(miiBlocks.data(), 1, WIIMOTE_MII_BLOCK_SIZE, f);
        std::fclose(f);
    }

    uint32_t GetSpeakerSampleRate() const {
        return std::clamp<uint32_t>(12000000u / std::max<uint32_t>(spkRateDiv, 250u), 1000u, 48000u);
    }

    void DecodeSpeakerData(const uint8_t* payload, uint8_t byteCount) {
        if (!spkEnabled || spkMuted || !payload || byteCount == 0) return;
        int16_t pcm[40]{};
        size_t outN = 0;
        const uint8_t n = std::min<uint8_t>(byteCount, 20u);
        if ((spkFormat & 0x40u) != 0) {
            for (uint8_t i = 0; i < n; ++i) {
                int32_t s = (int8_t)payload[i] * 256;
                s = (s * (int32_t)spkVolume) / 255;
                pcm[outN++] = (int16_t)std::clamp(s, -32768, 32767);
            }
        } else {
            static constexpr int32_t kYmSteps[8] = { 57, 57, 57, 57, 77, 102, 128, 153 };
            const int32_t vol = std::clamp<int32_t>(spkVolume, 0, 64);
            for (uint8_t i = 0; i < n; ++i) {
                const uint8_t byte = payload[i];
                for (int nibShift = 4; nibShift >= 0; nibShift -= 4) {
                    const uint8_t nib = (uint8_t)((byte >> nibShift) & 0x0Fu);
                    const int32_t delta = ((nib & 7) * 2 + 1) * spkStep / 8;
                    spkPredictor += (nib & 8) ? -delta : delta;
                    spkPredictor = std::clamp(spkPredictor, -32768, 32767);
                    spkStep = std::clamp((spkStep * kYmSteps[nib & 7]) / 64, 127, 24576);
                    const int32_t scaled = (spkPredictor * vol) / 64;
                    pcm[outN++] = (int16_t)std::clamp(scaled, -32768, 32767);
                }
            }
        }
        if (onSpeakerSamples && outN > 0) {
            onSpeakerSamples(pcm, outN, GetSpeakerSampleRate());
        }
    }

    void PushLog(const std::string& s) {
        if (btLogCount < 4000) {
            ++btLogCount;
            debugLogs.push_back(s);
        }
    }

    int32_t Open(const std::string&, uint32_t) override { return 21; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return 0; }
    int32_t Write(int32_t, const uint8_t*, uint32_t len) override { return (int32_t)len; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return 0; }
    int32_t IOCtl(int32_t, uint32_t, const uint8_t*, uint32_t, uint8_t* out, uint32_t outLen) override {
        if (out && outLen > 0) std::memset(out, 0, outLen);
        return 0;
    }
    int32_t IOCtlV(int32_t, uint32_t, uint32_t, uint32_t, const std::vector<uint8_t*>&, const std::vector<uint32_t>&) override { return 0; }

    void PushCmdComplete(uint16_t opcode, const std::vector<uint8_t>& extra = {}) {
        std::vector<uint8_t> ev;
        ev.push_back(0x0E);
        ev.push_back((uint8_t)(3 + extra.size()));
        ev.push_back(0x01); // Num HCI Command Packets
        ev.push_back((uint8_t)(opcode & 0xFF));
        ev.push_back((uint8_t)(opcode >> 8));
        ev.insert(ev.end(), extra.begin(), extra.end());
        hciEventQueue.push_back(std::move(ev));
    }

    void PushCmdStatus(uint16_t opcode, uint8_t status = 0x00) {
        hciEventQueue.push_back({
            0x0F, 0x04, status, 0x01,
            (uint8_t)(opcode & 0xFF), (uint8_t)(opcode >> 8)
        });
    }

    void PushAclL2cap(uint16_t cid, const std::vector<uint8_t>& payload) {
        uint16_t l2len = (uint16_t)payload.size();
        uint16_t aclLen = (uint16_t)(4 + l2len);
        std::vector<uint8_t> pkt;
        pkt.reserve(4 + aclLen);
        uint16_t hf = (connHandle & 0x0FFF) | (0x02 << 12); // PB=10 (first), BC=00
        pkt.push_back((uint8_t)(hf & 0xFF));
        pkt.push_back((uint8_t)(hf >> 8));
        pkt.push_back((uint8_t)(aclLen & 0xFF));
        pkt.push_back((uint8_t)(aclLen >> 8));
        pkt.push_back((uint8_t)(l2len & 0xFF));
        pkt.push_back((uint8_t)(l2len >> 8));
        pkt.push_back((uint8_t)(cid & 0xFF));
        pkt.push_back((uint8_t)(cid >> 8));
        pkt.insert(pkt.end(), payload.begin(), payload.end());
        aclInQueue.push_back(std::move(pkt));
    }

    void SendL2capSig(uint8_t code, uint8_t id, const std::vector<uint8_t>& data) {
        std::vector<uint8_t> p;
        p.reserve(4 + data.size());
        p.push_back(code);
        p.push_back(id);
        uint16_t l = (uint16_t)data.size();
        p.push_back((uint8_t)(l & 0xFF));
        p.push_back((uint8_t)(l >> 8));
        p.insert(p.end(), data.begin(), data.end());
        PushAclL2cap(0x0001, p);
    }

    static uint16_t WiimoteWireButtons(uint16_t b) {
        return b;
    }

    std::vector<uint8_t> BuildStatusReport(const WiiBtPadInput& pad) {
        uint16_t b = WiimoteWireButtons(pad.buttons);
        uint8_t leds = (uint8_t)(playerLeds.load(std::memory_order_relaxed) & 0x0Fu);
        uint8_t flags = (uint8_t)(((HasExtension() || mpMode != 0) ? 0x02u : 0x00u) | (leds << 4));
        return { 0xA1, 0x20, (uint8_t)(b & 0xFF), (uint8_t)(b >> 8), flags, 0x00, 0x00, 0xFF };
    }

    // --- Wii MotionPlus (registri 0xA60000, report 6 byte, passthrough) ---
    uint8_t ReadMpRegister(uint32_t off) const {
        if (off >= 0xFAu) {
            static const uint8_t mpId[6] = { 0x00, 0x00, 0xA6, 0x20, 0x00, 0x05 };
            return mpId[off - 0xFAu];
        }
        if (off >= 0x20u && off < 0x40u) {
            static const uint8_t cal[32] = {
                0x78,0xD9,0x78,0x38,0x77,0x9D,0x2F,0x0C,0xCF,0xF0,0x31,0xAD,0xC8,0x0B,0x5E,0x39,
                0x6F,0x81,0x7B,0x89,0x78,0x51,0x33,0x60,0xC9,0xF5,0x37,0xC1,0x2D,0xE9,0x15,0x8D
            };
            return cal[off - 0x20u];
        }
        if (off == 0xF0u) return 0x55;
        if (off == 0xF7u) return 0x0E;
        if (off >= 0x10u && off < 0x20u) return (off < 0x15u) ? 0x00 : 0xFF;
        if (off >= 0x40u && off < 0x50u) return 0xFF;
        if (off >= 0xD0u) return 0xFF;
        return 0x00;
    }

    void PackMp6(const WiiBtPadInput& pad, uint8_t out[6]) const {
        auto axis = [](float deg, bool& slow) -> uint16_t {
            deg = std::clamp(deg, -1200.0f, 1200.0f);
            slow = std::fabs(deg) <= 60.0f;
            const float scale = slow ? 13.768f : (13.768f * 440.0f / 2000.0f);
            return (uint16_t)std::clamp(8063 + (int)std::lround(deg * scale), 0, 16383);
        };
        bool sY = false, sR = false, sP = false;
        const uint16_t yaw = axis(pad.gyroYaw, sY);
        const uint16_t roll = axis(pad.gyroRoll, sR);
        const uint16_t pitch = axis(pad.gyroPitch, sP);
        out[0] = (uint8_t)(yaw & 0xFFu);
        out[1] = (uint8_t)(roll & 0xFFu);
        out[2] = (uint8_t)(pitch & 0xFFu);
        out[3] = (uint8_t)(((yaw >> 8) << 2) | (sY ? 2u : 0u) | (sP ? 1u : 0u));
        out[4] = (uint8_t)(((roll >> 8) << 2) | (sR ? 2u : 0u) | (HasExtension() ? 1u : 0u));
        out[5] = (uint8_t)(((pitch >> 8) << 2) | 0x02u);
    }

    void PackNunchukPt6(const WiiBtPadInput& pad, uint8_t out[6]) const {
        const int sx = std::clamp<int>(128 + (int)(pad.nunchukX * 95.0f), 30, 226);
        const int sy = std::clamp<int>(128 + (int)(pad.nunchukY * 95.0f), 30, 226);
        const int ax = std::clamp(512 + (int)std::lround(pad.nunchukAccelX * 200.0f), 0, 1023);
        const int ay = std::clamp(512 + (int)std::lround(pad.nunchukAccelY * 200.0f), 0, 1023);
        const int az = std::clamp(512 + (int)std::lround(pad.nunchukAccelZ * 200.0f), 0, 1023);
        out[0] = (uint8_t)sx;
        out[1] = (uint8_t)sy;
        out[2] = (uint8_t)(ax >> 2);
        out[3] = (uint8_t)(ay >> 2);
        out[4] = (uint8_t)(((az >> 3) & 0xFE) | (HasExtension() ? 1 : 0));
        out[5] = (uint8_t)((((az >> 1) & 0x03) << 6) | (((ay >> 1) & 1) << 5) | (((ax >> 1) & 1) << 4) |
                           (pad.nunchukC ? 0u : 0x08u) | (pad.nunchukZ ? 0u : 0x04u));
    }

    void PackClassicPt6(const WiiBtPadInput& pad, uint8_t out[6]) const {
        const int lx = std::clamp<int>(32 + (int)std::lround(pad.ccLeftX * 24.0f), 0, 63);
        const int ly = std::clamp<int>(32 + (int)std::lround(pad.ccLeftY * 24.0f), 0, 63);
        const int rx = std::clamp<int>(16 + (int)std::lround(pad.ccRightX * 12.0f), 0, 31);
        const int ry = std::clamp<int>(16 + (int)std::lround(pad.ccRightY * 12.0f), 0, 31);
        const int lt = std::clamp<int>((int)std::lround(pad.ccTrigL * 31.0f), 0, 31);
        const int rt = std::clamp<int>((int)std::lround(pad.ccTrigR * 31.0f), 0, 31);
        const uint16_t btn = pad.ccButtons;
        auto released = [&](uint16_t bit) -> uint32_t { return (btn & bit) ? 0u : 1u; }; // active-low su filo
        out[0] = (uint8_t)(((rx >> 3) & 0x03u) << 6 | ((lx >> 1) & 0x1Fu) << 1 | released(WiiClassicBtn::UP));
        out[1] = (uint8_t)(((rx >> 1) & 0x03u) << 6 | ((ly >> 1) & 0x1Fu) << 1 | released(WiiClassicBtn::DOWN));
        out[2] = (uint8_t)(((rx & 1u) << 7) | ((lt >> 3) & 0x03u) << 5 | (ry & 0x1Fu));
        out[3] = (uint8_t)(((lt & 0x07u) << 5) | (rt & 0x1Fu));
        out[4] = (uint8_t)((released(WiiClassicBtn::RIGHT) << 7) | (released(WiiClassicBtn::DOWN) << 6) |
                           (released(WiiClassicBtn::L) << 5) | (released(WiiClassicBtn::MINUS) << 4) |
                           (released(WiiClassicBtn::HOME) << 3) | (released(WiiClassicBtn::PLUS) << 2) |
                           (released(WiiClassicBtn::R) << 1) | (HasExtension() ? 1u : 0u));
        out[5] = (uint8_t)((released(WiiClassicBtn::ZL) << 7) | (released(WiiClassicBtn::B) << 6) |
                           (released(WiiClassicBtn::Y) << 5) | (released(WiiClassicBtn::A) << 4) |
                           (released(WiiClassicBtn::X) << 3) | (released(WiiClassicBtn::ZR) << 2));
    }

    void HandleHciCmd(const uint8_t* data, uint32_t len) {
        if (!data || len < 3) return;
        uint16_t opcode = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
        char hexbuf[64];
        snprintf(hexbuf, sizeof(hexbuf), "[BT-HCI] op=0x%04X plen=%u", opcode, (len >= 3 ? data[2] : 0u));
        PushLog(hexbuf);

        switch (opcode) {
            case 0x0C03: // HCI_Reset
                scanEnable = 0;
                connRequested = false;
                aclConnected = false;
                ctrlDcid = 0;
                intrDcid = 0;
                ctrlOpen = ctrlHostCfg = ctrlDevCfg = false;
                intrOpen = intrHostCfg = intrDevCfg = false;
                l2capCtlReqSent = l2capIntrReqSent = false;
                l2capSigId = 1;
                extCryptoEnabled = false;
                extCryptoReady = false;
                extKeyMask = 0;
                spkEnabled = false;
                spkMuted = false;
                spkPredictor = 0;
                spkStep = 127;
                playerLeds.store(0, std::memory_order_relaxed);
                rumbleActive.store(false, std::memory_order_relaxed);
                PushCmdComplete(opcode, { 0x00 });
                break;
            case 0x1001: // Read_Local_Version_Information
                PushCmdComplete(opcode, { 0x00, 0x03, 0x00,0x00, 0x03, 0x0F,0x00, 0x09,0x03 });
                break;
            case 0x1002: { // Read_Local_Supported_Commands
                std::vector<uint8_t> ex(65, 0xFF);
                ex[0] = 0x00;
                PushCmdComplete(opcode, ex);
                break;
            }
            case 0x1003: // Read_Local_Supported_Features
                PushCmdComplete(opcode, { 0x00, 0xFF,0xFF,0x8F,0xFE,0x9B,0xF9,0x00,0x80 });
                break;
            case 0x1005: // Read_Buffer_Size
                PushCmdComplete(opcode, { 0x00, 0x55,0x01, 0x40, 0x0A,0x00, 0x08,0x00 });
                break;
            case 0x1009: // Read_BD_ADDR
                PushCmdComplete(opcode, { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 });
                break;
            case 0x0C0D: { // Read_Stored_Link_Key (HCI 0x0C0D: BD_ADDR[6], read_all_flag[1])
                char lb[96];
                snprintf(lb, sizeof(lb), "[BT-HCI] 0x0C0D len=%u flag=%u mac=%02X:%02X:%02X:%02X:%02X:%02X",
                         len, (len >= 10) ? data[9] : 0,
                         len >= 9 ? data[3] : 0, len >= 9 ? data[4] : 0, len >= 9 ? data[5] : 0,
                         len >= 9 ? data[6] : 0, len >= 9 ? data[7] : 0, len >= 9 ? data[8] : 0);
                PushLog(lb);
                if (len >= 10 && data[9] == 0) {
                    PushCmdComplete(opcode, { 0x00, 0x10, 0x00, 0x00, 0x00 });
                } else {
                    std::vector<uint8_t> lk = {
                        pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5],
                        0x77, 0x69, 0x69, 0x72, 0x65, 0x63, 0x6F, 0x6D, 0x70, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37
                    };
                    hciEventQueue.push_back({
                        0x15, (uint8_t)(1 + lk.size()), 0x01,
                        lk[0], lk[1], lk[2], lk[3], lk[4], lk[5],
                        lk[6], lk[7], lk[8], lk[9], lk[10], lk[11], lk[12], lk[13],
                        lk[14], lk[15], lk[16], lk[17], lk[18], lk[19], lk[20], lk[21]
                    });
                    PushCmdComplete(opcode, { 0x00, 0x10, 0x00, 0x01, 0x00 });
                }
                break;
            }
            case 0x0C11: // Write_Stored_Link_Key
                PushCmdComplete(opcode, { 0x00, (len >= 4) ? data[3] : (uint8_t)1 });
                break;
            case 0x0C12: // Delete_Stored_Link_Key
                PushCmdComplete(opcode, { 0x00, 0x00, 0x00 });
                break;
            case 0x0C14: { // Read_Local_Name
                std::vector<uint8_t> ex(249, 0x00);
                ex[0] = 0x00;
                std::memcpy(&ex[1], "Wii", 3);
                PushCmdComplete(opcode, ex);
                break;
            }
            case 0x0C1A: // Write_Scan_Enable
                scanEnable = (len >= 4) ? data[3] : 0;
                {
                    char sb[64];
                    snprintf(sb, sizeof(sb), "[BT-HCI] scanEnable=0x%02X", scanEnable);
                    PushLog(sb);
                }
                PushCmdComplete(opcode, { 0x00 });
                if ((scanEnable & 0x02) && !connRequested && !aclConnected) {
                    connRequested = true;
                    sessionStarted = true;
                    lastLinkAttemptTick = 0;
                    hciEventQueue.push_back({
                        0x04, 0x0A,
                        pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5],
                        0x04, 0x25, 0x00, 0x01
                    });
                }
                break;
            case 0x0C23: // Read_Class_Of_Device
                PushCmdComplete(opcode, { 0x00, 0x04, 0x04, 0x00 });
                break;
            case 0x0405: // Create_Connection
                if (len >= 9) std::memcpy(pairedMac, &data[3], 6);
                PushCmdStatus(opcode, 0x00);
                aclConnected = true;
                sessionStarted = true;
                hciEventQueue.push_back({
                    0x03, 0x0B, 0x00,
                    (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8),
                    pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5],
                    0x01, 0x00
                });
                break;
            case 0x0406: { // Disconnect
                uint16_t discH = (len >= 5) ? (uint16_t)(data[3] | (data[4] << 8)) : 0;
                uint8_t  discR = (len >= 6) ? data[5] : 0;
                char lb[64];
                snprintf(lb, sizeof(lb), "[BT-HCI] 0x0406 Disconnect hdl=0x%04X reason=0x%02X", discH, discR);
                PushLog(lb);
                PushCmdStatus(opcode, 0x00);
                aclConnected = false;
                ctrlOpen = false;
                intrOpen = false;
                connRequested = false;
                ctrlDcid = intrDcid = 0;
                ctrlHostCfg = ctrlDevCfg = intrHostCfg = intrDevCfg = false;
                l2capCtlReqSent = l2capIntrReqSent = false;
                l2capSigId = 1;
                playerLeds.store(0, std::memory_order_relaxed);
                rumbleActive.store(false, std::memory_order_relaxed);
                PushLog("[BT-LINK] Disconnect dal gioco: Wiimote tenuto pronto alla riconnessione");
                hciEventQueue.push_back({
                    0x05, 0x04, 0x00,
                    (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8),
                    0x16
                });
                break;
            }
            case 0x0409: // Accept_Connection_Request
                if (len >= 9) std::memcpy(pairedMac, &data[3], 6);
                PushCmdStatus(opcode, 0x00);
                aclConnected = true;
                sessionStarted = true;
                PushLog("[BT-LINK] Connection Complete verso il gioco");
                hciEventQueue.push_back({
                    0x03, 0x0B, 0x00,
                    (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8),
                    pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5],
                    0x01, 0x00
                });
                break;
            case 0x040B: // Link_Key_Request_Reply
                PushCmdComplete(opcode, { 0x00, pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5] });
                hciEventQueue.push_back({ 0x06, 0x03, 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8) });
                break;
            case 0x040C: // Link_Key_Request_Negative_Reply
                PushCmdComplete(opcode, { 0x00, pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5] });
                break;
            case 0x0411: // Authentication_Requested
                PushCmdStatus(opcode, 0x00);
                hciEventQueue.push_back({ 0x17, 0x06, pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5] });
                break;
            case 0x0419: { // Remote_Name_Request
                PushCmdStatus(opcode, 0x00);
                std::vector<uint8_t> ev(257, 0);
                ev[0] = 0x07; ev[1] = 0xFF; ev[2] = 0x00;
                std::memcpy(&ev[3], pairedMac, 6);
                const char* nm = "Nintendo RVL-CNT-01";
                std::memcpy(&ev[9], nm, std::strlen(nm));
                hciEventQueue.push_back(std::move(ev));
                break;
            }
            case 0x041B: // Read_Remote_Supported_Features
                PushCmdStatus(opcode, 0x00);
                hciEventQueue.push_back({
                    0x0B, 0x0B, 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8),
                    0xBC, 0x02, 0x04, 0x38, 0x08, 0x00, 0x00, 0x00
                });
                break;
            case 0x041D: // Read_Remote_Version_Information
                PushCmdStatus(opcode, 0x00);
                hciEventQueue.push_back({
                    0x0C, 0x08, 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8),
                    0x02, 0x0F, 0x00, 0x00, 0x00
                });
                break;
            case 0x041F: // Read_Clock_Offset
                PushCmdStatus(opcode, 0x00);
                hciEventQueue.push_back({ 0x1C, 0x05, 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8), 0x00, 0x00 });
                break;
            case 0x080B: // Switch_Role
                PushCmdStatus(opcode, 0x00);
                hciEventQueue.push_back({
                    0x12, 0x08, 0x00,
                    pairedMac[0], pairedMac[1], pairedMac[2], pairedMac[3], pairedMac[4], pairedMac[5],
                    (uint8_t)((len >= 10) ? data[9] : 0x00u)
                });
                break;
            case 0x080C: // Read_Link_Policy_Settings
                PushCmdComplete(opcode, { 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8), 0x05, 0x00 });
                break;
            case 0x040F: // Change_Connection_Packet_Type
                PushCmdStatus(opcode, 0x00);
                hciEventQueue.push_back({
                    0x1D, 0x04, 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8), 0x18, 0xCC
                });
                break;
            case 0x0C37: // Write_Automatic_Flush_Timeout
                PushCmdComplete(opcode, { 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8) });
                MaybeStartCtrlChannel();
                break;
            case 0x080D: // Write_Link_Policy_Settings
            case 0x080F: // Write_Link_Supervision_Timeout
                PushCmdComplete(opcode, { 0x00, (uint8_t)(connHandle & 0xFF), (uint8_t)(connHandle >> 8) });
                MaybeStartCtrlChannel();
                break;
            default:
                PushCmdComplete(opcode, { 0x00 });
                break;
        }
    }

    void MaybeStartCtrlChannel() {
        if (aclConnected && !l2capCtlReqSent) {
            l2capCtlReqSent = true;
            PushLog("[BT-L2CAP] Wiimote CONN_REQ psm=0x0011");
            SendL2capSig(0x02, l2capSigId++, {
                0x11, 0x00, (uint8_t)(ctrlScid & 0xFF), (uint8_t)(ctrlScid >> 8)
            });
        }
    }

    void MaybeStartIntrChannel() {
        if (aclConnected && ctrlOpen && !l2capIntrReqSent) {
            l2capIntrReqSent = true;
            PushLog("[BT-L2CAP] Wiimote CONN_REQ psm=0x0013");
            SendL2capSig(0x02, l2capSigId++, {
                0x13, 0x00, (uint8_t)(intrScid & 0xFF), (uint8_t)(intrScid >> 8)
            });
        }
    }

    void HandleAclOut(const uint8_t* data, uint32_t len, const WiiBtPadInput& pad) {
        if (!data || len < 8) return;
        uint16_t h = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
        uint16_t hdl = h & 0x0FFF;
        hciEventQueue.push_back({
            0x13, 0x05, 0x01, (uint8_t)(hdl & 0xFF), (uint8_t)(hdl >> 8), 0x01, 0x00
        });

        uint16_t cid = (uint16_t)data[6] | ((uint16_t)data[7] << 8);
        if (cid == 0x0001 && len >= 12) { // L2CAP Signaling
            uint8_t code = data[8];
            uint8_t id   = data[9];
            char logbuf[64];
            snprintf(logbuf, sizeof(logbuf), "[BT-L2CAP] sig code=0x%02X id=%u len=%u", code, id, len);
            PushLog(logbuf);

            if (code == 0x02 && len >= 16) { // L2CAP_CONN_REQ (Host -> Wiimote)
                uint16_t psm  = (uint16_t)data[12] | ((uint16_t)data[13] << 8);
                uint16_t hostCid = (uint16_t)data[14] | ((uint16_t)data[15] << 8);
                uint16_t localCid = (psm == 0x0011) ? ctrlScid : (psm == 0x0013) ? intrScid : 0x0042;
                {
                    char cb[80];
                    snprintf(cb, sizeof(cb), "[BT-L2CAP] connReq psm=0x%04X hostCid=0x%04X", psm, hostCid);
                    PushLog(cb);
                }
                if (psm == 0x0011) { ctrlDcid = hostCid; l2capCtlReqSent = true; }
                else if (psm == 0x0013) { intrDcid = hostCid; l2capIntrReqSent = true; }
                SendL2capSig(0x03, id, {
                    (uint8_t)(localCid & 0xFF), (uint8_t)(localCid >> 8),
                    (uint8_t)(hostCid & 0xFF), (uint8_t)(hostCid >> 8),
                    0x00, 0x00, 0x00, 0x00
                });
                SendL2capSig(0x04, l2capSigId++, {
                    (uint8_t)(hostCid & 0xFF), (uint8_t)(hostCid >> 8),
                    0x00, 0x00,
                    0x01, 0x02, 0xB9, 0x00
                });
            } else if (code == 0x03 && len >= 20) { // L2CAP_CONN_RSP (Host response to Wiimote CONN_REQ)
                uint16_t hostCid  = (uint16_t)data[12] | ((uint16_t)data[13] << 8);
                uint16_t localCid = (uint16_t)data[14] | ((uint16_t)data[15] << 8);
                uint16_t result   = (uint16_t)data[16] | ((uint16_t)data[17] << 8);
                if (result == 0) {
                    if (localCid == ctrlScid) ctrlDcid = hostCid;
                    else if (localCid == intrScid) intrDcid = hostCid;
                    SendL2capSig(0x04, l2capSigId++, {
                        (uint8_t)(hostCid & 0xFF), (uint8_t)(hostCid >> 8),
                        0x00, 0x00,
                        0x01, 0x02, 0xB9, 0x00
                    });
                }
            } else if (code == 0x04 && len >= 16) { // L2CAP_CONFIG_REQ
                uint16_t targetLocalCid = (uint16_t)data[12] | ((uint16_t)data[13] << 8);
                uint16_t hostCid = (targetLocalCid == ctrlScid) ? ctrlDcid : (targetLocalCid == intrScid) ? intrDcid : targetLocalCid;
                SendL2capSig(0x05, id, {
                    (uint8_t)(hostCid & 0xFF), (uint8_t)(hostCid >> 8),
                    0x00, 0x00, 0x00, 0x00
                });
                if (targetLocalCid == ctrlScid) {
                    ctrlHostCfg = true;
                    if (ctrlHostCfg && ctrlDevCfg) { ctrlOpen = true; MaybeStartIntrChannel(); }
                } else if (targetLocalCid == intrScid) {
                    intrHostCfg = true;
                    if (intrHostCfg && intrDevCfg) { intrOpen = true; PushAclL2cap(intrDcid, BuildStatusReport(pad)); }
                }
            } else if (code == 0x05 && len >= 14) { // L2CAP_CONFIG_RSP
                uint16_t peerLocalCid = (uint16_t)data[12] | ((uint16_t)data[13] << 8);
                if (peerLocalCid == ctrlScid || peerLocalCid == ctrlDcid) {
                    ctrlDevCfg = true;
                    if (ctrlHostCfg && ctrlDevCfg) { ctrlOpen = true; MaybeStartIntrChannel(); }
                } else if (peerLocalCid == intrScid || peerLocalCid == intrDcid) {
                    intrDevCfg = true;
                    if (intrHostCfg && intrDevCfg && intrDcid != 0) { intrOpen = true; PushAclL2cap(intrDcid, BuildStatusReport(pad)); }
                }
            } else if (code == 0x06 && len >= 16) { // L2CAP_DISCONN_REQ
                SendL2capSig(0x07, id, { data[12], data[13], data[14], data[15] });
            } else if (code == 0x0A && len >= 14) { // L2CAP_INFO_REQ
                SendL2capSig(0x0B, id, { data[12], data[13], 0x01, 0x00 });
            }
        } else if ((cid == ctrlScid || cid == intrScid || cid == ctrlDcid || cid == intrDcid) && len >= 10 && intrDcid != 0) {
            uint8_t hdr = data[8];
            uint8_t repId = data[9];
            char logbuf[64];
            snprintf(logbuf, sizeof(logbuf), "[BT-HID] cid=0x%04X hdr=0x%02X rep=0x%02X len=%u", cid, hdr, repId, len);
            PushLog(logbuf);
            // Bit 0 of payload byte 0 sets rumble on every Wiimote output report (0x10..0x1A).
            if (repId >= 0x10 && repId <= 0x1A && len >= 11) {
                const bool newRumble = (data[10] & 0x01u) != 0;
                const bool rumbleChanged = (newRumble != rumbleActive.load(std::memory_order_relaxed));
                rumbleActive.store(newRumble, std::memory_order_relaxed);
                bool ledsChanged = false;
                if (repId == 0x11) {
                    const uint8_t newLeds = (uint8_t)((data[10] >> 4) & 0x0Fu);
                    ledsChanged = (newLeds != playerLeds.load(std::memory_order_relaxed));
                    playerLeds.store(newLeds, std::memory_order_relaxed);
                }
                if (rumbleChanged || ledsChanged) {
                    char fbuf[64];
                    snprintf(fbuf, sizeof(fbuf), "[BT-HID] LED=0x%X rumble=%d",
                             (unsigned)playerLeds.load(std::memory_order_relaxed),
                             rumbleActive.load(std::memory_order_relaxed) ? 1 : 0);
                    PushLog(fbuf);
                }
            }
            if (repId == 0x12 && len >= 12) { // Set Data Reporting Mode
                reportMode = data[11];
                {
                    char mb[64];
                    snprintf(mb, sizeof(mb), "[BT-MODE] reportMode=0x%02X", reportMode);
                    PushLog(mb);
                }
                PushAclL2cap(intrDcid, { 0xA1, 0x22, (uint8_t)(pad.buttons & 0xFF), (uint8_t)(pad.buttons >> 8), 0x12, 0x00 });
            } else if (repId == 0x14 && len >= 11) { // Speaker Enable
                spkEnabled = (data[10] & 0x04u) != 0;
                if (!spkEnabled) { spkPredictor = 0; spkStep = 127; }
            } else if (repId == 0x19 && len >= 11) { // Speaker Mute
                spkMuted = (data[10] & 0x04u) != 0;
            } else if (repId == 0x18 && len >= 11) { // Speaker Audio Data
                ++speakerPacketsReceived;
                const uint8_t hdrLen = (uint8_t)(data[10] >> 3);
                const uint8_t byteLen = (uint8_t)std::min<uint32_t>(hdrLen, std::min<uint32_t>(len - 11u, 20u));
                DecodeSpeakerData(data + 11, byteLen);
            } else if (repId == 0x15) { // Status Request
                PushAclL2cap(intrDcid, BuildStatusReport(pad));
            } else if (repId == 0x16) { // Write Mem/Reg
                uint32_t waddr = (len >= 14) ? (((uint32_t)data[11] << 16) | ((uint32_t)data[12] << 8) | data[13]) : 0;
                uint8_t wlen = (len >= 15) ? data[14] : 0;
                uint8_t w0 = (len >= 16) ? data[15] : 0;
                uint8_t w1 = (len >= 17) ? data[16] : 0;
                uint8_t w2 = (len >= 18) ? data[17] : 0;
                uint8_t w3 = (len >= 19) ? data[18] : 0;
                uint8_t w4 = (len >= 20) ? data[19] : 0;
                uint8_t w5 = (len >= 21) ? data[20] : 0;
                char wlog[128];
                snprintf(wlog, sizeof(wlog), "[BT-HID] W flags=0x%02X addr=0x%06X len=%u d=%02X %02X %02X %02X %02X %02X",
                    (len >= 11 ? data[10] : 0), waddr, wlen, w0, w1, w2, w3, w4, w5);
                PushLog(wlog);
                if (waddr == 0xA600F0u && wlen >= 1) {
                    if (w0 == 0x55) mpInit55 = true;
                } else if (waddr == 0xA600FEu && wlen >= 1) {
                    if (w0 == 4 || w0 == 5 || w0 == 7) {
                        mpMode = w0;
                        mpPtToggle = false;
                        PushAclL2cap(intrDcid, BuildStatusReport(pad));
                    }
                } else if (waddr == 0xA400F0u && wlen >= 1) {
                    if (w0 == 0x55) {
                        extCryptoEnabled = false;
                        extCryptoReady = false;
                        extKeyMask = 0;
                        if (mpMode != 0) {
                            mpMode = 0;
                            mpPtToggle = false;
                            PushAclL2cap(intrDcid, BuildStatusReport(pad));
                            PushAclL2cap(intrDcid, BuildStatusReport(pad));
                        }
                    } else if (w0 == 0xAA) {
                        extCryptoEnabled = true;
                        extCryptoReady = false;
                        extKeyMask = 0;
                    }
                } else if (len >= 11 && !(data[10] & 0x04u) && waddr >= WIIMOTE_MII_MEM_ADDR &&
                           waddr < WIIMOTE_MII_MEM_ADDR + (uint32_t)WIIMOTE_MII_BLOCKS_SIZE && wlen > 0) {
                    // Scrittura memoria Wiimote (non-registro) nei blocchi Mii: persiste su mii.bin
                    uint32_t off = waddr - WIIMOTE_MII_MEM_ADDR;
                    for (uint32_t i = 0; i < wlen && off + i < WIIMOTE_MII_BLOCKS_SIZE && (15u + i) < len; ++i)
                        miiBlocks[off + i] = data[15 + i];
                    PersistMiiBlocks();
                } else if (waddr >= 0xA40040u && waddr <= 0xA4004Fu) {
                    uint32_t baseOff = waddr - 0xA40040u;
                    for (uint32_t i = 0; i < wlen && baseOff + i < 16u && (15u + i) < len; ++i) {
                        extKey[baseOff + i] = data[15 + i];
                        extKeyMask |= (uint16_t)(1u << (baseOff + i));
                    }
                    if (extKeyMask == 0xFFFFu) {
                        extCryptoReady = TryDeriveExtKeys(extKey, extFt, extSb);
                        char klog[96];
                        snprintf(klog, sizeof(klog), "[BT-EXT] Crypto key ready=%d", extCryptoReady ? 1 : 0);
                        PushLog(klog);
                    }
                } else if (waddr >= 0xA20001u && waddr <= 0xA2000Au) {
                    const uint32_t baseOff = waddr - 0xA20001u;
                    for (uint32_t i = 0; i < wlen && baseOff + i < 10u && (15u + i) < len; ++i) {
                        spkRegs[baseOff + i] = data[15 + i];
                    }
                    // Register block 0xA20001..08 configures format, LE sample-rate divisor, and volume.
                    if (baseOff <= 5u && baseOff + wlen >= 5u) {
                        spkFormat = spkRegs[1];
                        const uint16_t div = (uint16_t)spkRegs[2] | ((uint16_t)spkRegs[3] << 8);
                        if (div >= 250u) spkRateDiv = div;
                        spkVolume = spkRegs[4];
                        spkPredictor = 0;
                        spkStep = 127;
                    }
                }
                PushAclL2cap(intrDcid, { 0xA1, 0x22, (uint8_t)(pad.buttons & 0xFF), (uint8_t)(pad.buttons >> 8), 0x16, 0x00 });
            } else if (repId == 0x17 && len >= 16) { // Read Mem/Reg
                uint32_t addr = ((uint32_t)data[11] << 16) | ((uint32_t)data[12] << 8) | data[13];
                uint16_t rlen = ((uint16_t)data[14] << 8) | data[15];
                bool isReg = (data[10] & 0x04) != 0;
                char rlog[96];
                snprintf(rlog, sizeof(rlog), "[BT-HID] R flags=0x%02X isReg=%d addr=0x%06X rlen=%u", data[10], isReg ? 1 : 0, addr, rlen);
                PushLog(rlog);
                uint32_t sent = 0;
                while (sent < rlen) {
                    uint32_t curAddr = addr + sent;
                    uint8_t chunk = (uint8_t)std::min<uint32_t>(16u, rlen - sent);
                    std::vector<uint8_t> pkt(23, 0);
                    pkt[0] = 0xA1;
                    pkt[1] = 0x21;
                    pkt[2] = (uint8_t)(pad.buttons & 0xFF);
                    pkt[3] = (uint8_t)(pad.buttons >> 8);
                    // 0xA60000 letto mentre MotionPlus e' attivato: errore HID 0x07 (come hardware).
                    // Da disattivato, lo spazio e' leggibile (ID/calibration in ReadMpRegister).
                    if (isReg && (curAddr & 0xFF0000u) == 0xA60000u && mpMode != 0) {
                        pkt[4] = (uint8_t)((((chunk - 1) << 4) & 0xF0) | 0x07);
                        pkt[5] = (uint8_t)((curAddr >> 8) & 0xFF);
                        pkt[6] = (uint8_t)(curAddr & 0xFF);
                        PushAclL2cap(intrDcid, pkt);
                        break;
                    }
                    pkt[4] = (uint8_t)(((chunk - 1) << 4) & 0xF0);
                    pkt[5] = (uint8_t)((curAddr >> 8) & 0xFF);
                    pkt[6] = (uint8_t)(curAddr & 0xFF);
                    for (uint8_t k = 0; k < chunk; ++k) {
                        uint32_t a = curAddr + k;
                        uint8_t val = 0x00;
                        if (!isReg) {
                            if (a >= WIIMOTE_MII_MEM_ADDR && a < WIIMOTE_MII_MEM_ADDR + (uint32_t)WIIMOTE_MII_BLOCKS_SIZE) {
                                val = miiBlocks[a - WIIMOTE_MII_MEM_ADDR];
                            } else if (a >= 0x16 && a < 0x2A) {
                                static const uint8_t accCal[10] = {
                                    0x80, 0x80, 0x80, 0x00, 0x99, 0x99, 0x99, 0x00, 0x00, 0xA0
                                };
                                val = accCal[(a - 0x16) % 10];
                            }
                        } else if ((a & 0xFF0000u) == 0xA20000u) {
                            uint32_t off = a & 0xFFu;
                            if (off >= 0x01u && off <= 0x0Au) val = spkRegs[off - 0x01u];
                        } else if ((a & 0xFF0000u) == 0xA60000u) {
                            val = ReadMpRegister(a & 0xFFu);
                        } else if ((a & 0xFF0000u) == 0xA40000u) {
                            uint32_t off = a & 0xFFu;
                            if (mpMode != 0 && off < 6u) {
                                uint8_t mpb[6];
                                PackMp6(pad, mpb);
                                val = mpb[off];
                            } else if (off >= 0xFA && off <= 0xFF) {
                                static const uint8_t nunchukId[6] = { 0x00, 0x00, 0xA4, 0x20, 0x00, 0x00 };
                                static const uint8_t classicId[6] = { 0x00, 0x00, 0xA4, 0x20, 0x01, 0x01 };
                                static const uint8_t mpActiveId[6] = { 0x00, 0x00, 0xA4, 0x20, 0x04, 0x05 };
                                val = (mpMode != 0) ? mpActiveId[off - 0xFA]
                                    : (extType == WII_EXT_CLASSIC) ? classicId[off - 0xFA]
                                    : (extType == WII_EXT_NUNCHUK) ? nunchukId[off - 0xFA] : 0xFF;
                            } else if (off >= 0x20 && off < 0x40) {
                                static const uint8_t nCal[16] = {
                                    0x80,0x80,0x80,0x00, 0xB3,0xB3,0xB3,0x00,
                                    0xE2,0x1E,0x80, 0xE2,0x1E,0x80, 0xEE,0x31
                                };
                                static const uint8_t cCal[16] = {
                                    0xE0,0x20,0x80, 0xE0,0x20,0x80,
                                    0xE0,0x20,0x80, 0xE0,0x20,0x80,
                                    0x00,0x00, 0x55,0xFF
                                };
                                val = (extType == WII_EXT_CLASSIC) ? cCal[(off - 0x20) % 16] : nCal[(off - 0x20) % 16];
                            }
                            if (extCryptoEnabled && extCryptoReady) {
                                val = EncryptExtByte(val, off);
                            }
                        }
                        pkt[7 + k] = val;
                    }
                    PushAclL2cap(intrDcid, pkt);
                    sent += chunk;
                }
            } else {
                PushAclL2cap(intrDcid, { 0xA1, 0x22, (uint8_t)(pad.buttons & 0xFF), (uint8_t)(pad.buttons >> 8), repId, 0x00 });
            }
        }
    }

    void PushPeriodicInputReport(const WiiBtPadInput& pad) {
        if (!aclConnected || !intrOpen || intrDcid == 0) return;
        std::vector<uint8_t> pkt(23, 0);
        pkt[0] = 0xA1;
        pkt[1] = reportMode;
        pkt[2] = (uint8_t)(pad.buttons & 0xFF);
        pkt[3] = (uint8_t)(pad.buttons >> 8);
        size_t totalSize = 4;

        // Byte 4..6 = Accelerometer (center 0x80) when present
        auto WriteAccel = [&](size_t idx) {
            pkt[idx + 0] = (uint8_t)std::clamp<int>(128 + (int)(pad.accelX * 26.0f), 0, 255);
            pkt[idx + 1] = (uint8_t)std::clamp<int>(128 + (int)(pad.accelY * 26.0f), 0, 255);
            pkt[idx + 2] = (uint8_t)std::clamp<int>(128 + (int)(pad.accelZ * 26.0f), 0, 255);
        };
        auto CalcIrDots = [&](int& x1, int& x2, int& cy) {
            int cx = std::clamp<int>((int)((1.0f - pad.irX) * 800.0f) + 112, 70, 953);
            cy = std::clamp<int>((int)(pad.irY * 600.0f) + 84, 0, 767);
            x1 = std::clamp(cx - 70, 0, 1023);
            x2 = std::clamp(cx + 70, 0, 1023);
        };
        // Basic 10B IR (2 points): Wii camera mirrors X (1.0f - irX) and WPAD inverts Y internally (767 - cy)
        auto WriteIr10 = [&](size_t idx) {
            int x1, x2, cy;
            CalcIrDots(x1, x2, cy);
            pkt[idx + 0] = (uint8_t)(x1 & 0xFF);
            pkt[idx + 1] = (uint8_t)(cy & 0xFF);
            pkt[idx + 2] = (uint8_t)(((cy >> 8) << 6) | ((x1 >> 8) << 4) | ((cy >> 8) << 2) | (x2 >> 8));
            pkt[idx + 3] = (uint8_t)(x2 & 0xFF);
            pkt[idx + 4] = (uint8_t)(cy & 0xFF);
            for (size_t i = 5; i < 10; ++i) pkt[idx + i] = 0xFF;
        };
        // Extended 12B IR (4 objects x 3 bytes each, used by report 0x33)
        auto WriteIr12 = [&](size_t idx) {
            int x1, x2, cy;
            CalcIrDots(x1, x2, cy);
            auto WriteDot = [&](size_t off, int x, uint8_t size) {
                pkt[off + 0] = (uint8_t)(x & 0xFF);
                pkt[off + 1] = (uint8_t)(cy & 0xFF);
                pkt[off + 2] = (uint8_t)(((cy >> 8) << 6) | ((x >> 8) << 4) | (size & 0x0F));
            };
            WriteDot(idx + 0, x1, 5);
            WriteDot(idx + 3, x2, 5);
            for (size_t i = 6; i < 12; ++i) pkt[idx + i] = 0xFF;
        };
        auto WriteExt6 = [&](size_t idx) {
            if (mpMode == 4) {
                uint8_t mp[6];
                PackMp6(pad, mp);
                for (int i = 0; i < 6; ++i) pkt[idx + i] = mp[i];
            } else if (mpMode == 5 || mpMode == 7) {
                uint8_t mpd[6];
                if (!mpPtToggle) PackMp6(pad, mpd);
                else if (mpMode == 5) PackNunchukPt6(pad, mpd);
                else PackClassicPt6(pad, mpd);
                mpPtToggle = !mpPtToggle;
                for (int i = 0; i < 6; ++i) pkt[idx + i] = mpd[i];
            } else if (extType == WII_EXT_CLASSIC) {
                const uint8_t lx = (uint8_t)std::clamp<int>(32 + (int)std::lround(pad.ccLeftX * 24.0f), 0, 63);
                const uint8_t ly = (uint8_t)std::clamp<int>(32 + (int)std::lround(pad.ccLeftY * 24.0f), 0, 63);
                const uint8_t rx = (uint8_t)std::clamp<int>(16 + (int)std::lround(pad.ccRightX * 12.0f), 0, 31);
                const uint8_t ry = (uint8_t)std::clamp<int>(16 + (int)std::lround(pad.ccRightY * 12.0f), 0, 31);
                const uint8_t lt = (uint8_t)std::clamp<int>((int)std::lround(pad.ccTrigL * 31.0f), 0, 31);
                const uint8_t rt = (uint8_t)std::clamp<int>((int)std::lround(pad.ccTrigR * 31.0f), 0, 31);
                pkt[idx + 0] = (uint8_t)((lx & 0x3Fu) | ((rx & 0x18u) << 3));
                pkt[idx + 1] = (uint8_t)((ly & 0x3Fu) | ((rx & 0x06u) << 5));
                pkt[idx + 2] = (uint8_t)((ry & 0x1Fu) | ((lt & 0x18u) << 2) | ((rx & 0x01u) << 7));
                pkt[idx + 3] = (uint8_t)((rt & 0x1Fu) | ((lt & 0x07u) << 5));
                const uint16_t activeLow = (uint16_t)~(pad.ccButtons & 0xFFFEu);
                pkt[idx + 4] = (uint8_t)(activeLow & 0xFFu);
                pkt[idx + 5] = (uint8_t)(activeLow >> 8);
            } else if (extType == WII_EXT_NUNCHUK) {
                pkt[idx + 0] = (uint8_t)std::clamp<int>(128 + (int)(pad.nunchukX * 95.0f), 30, 226);
                pkt[idx + 1] = (uint8_t)std::clamp<int>(128 + (int)(pad.nunchukY * 95.0f), 30, 226);
                pkt[idx + 2] = (uint8_t)std::clamp<int>(128 + (int)std::lround(pad.nunchukAccelX * 51.0f), 0, 255);
                pkt[idx + 3] = (uint8_t)std::clamp<int>(128 + (int)std::lround(pad.nunchukAccelY * 51.0f), 0, 255);
                pkt[idx + 4] = (uint8_t)std::clamp<int>(128 + (int)std::lround(pad.nunchukAccelZ * 51.0f), 0, 255);
                uint8_t btn = 0x03; // active-low C(bit1) Z(bit0)
                if (pad.nunchukZ) btn &= ~0x01u;
                if (pad.nunchukC) btn &= ~0x02u;
                pkt[idx + 5] = btn;
            } else {
                for (size_t i = 0; i < 6; ++i) pkt[idx + i] = 0xFFu;
                return;
            }
            for (uint32_t i = 0; i < 6; ++i) {
                pkt[idx + i] = EncryptExtByte(pkt[idx + i], i);
            }
        };

        switch (reportMode) {
            case 0x30: totalSize = 4; break;
            case 0x31: WriteAccel(4); totalSize = 7; break;
            case 0x32: WriteExt6(4); totalSize = 12; break;
            case 0x33: WriteAccel(4); WriteIr12(7); totalSize = 19; break;
            case 0x34: WriteExt6(4); totalSize = 23; break;
            case 0x35: WriteAccel(4); WriteExt6(7); totalSize = 23; break;
            case 0x36: WriteIr10(4); WriteExt6(14); totalSize = 23; break;
            case 0x37: WriteAccel(4); WriteIr10(7); WriteExt6(17); totalSize = 23; break;
            default:   WriteAccel(4); WriteExt6(7); pkt[1] = 0x35; totalSize = 23; break;
        }
        pkt.resize(totalSize);
        if (aclInQueue.size() < 4) {
            PushAclL2cap(intrDcid, pkt);
            ++periodicPushes;
        }
    }
};

/// File system NAND virtuale (/dev/fs e path /title/..., /shared2/...) mappato nella cartella locale `nand/`.
class DeviceFileSystem : public IOSDevice {
    struct OpenFile {
        std::string hostPath;
        uint32_t offset = 0;
    };
    std::unordered_map<int32_t, OpenFile> files;
    int32_t lastOpenedHandle = 0;

    struct FsAttr {
        uint32_t uid = 0;
        uint16_t gid = 0;
        uint8_t modes[3] = {3, 3, 3};
        uint8_t attr = 0;
    };
    std::unordered_map<std::string, FsAttr> attrByPath;

    static FsAttr ParseAttrBlock(const uint8_t* ptr) {
        FsAttr a;
        if (!ptr) return a;
        uint32_t rawUid;
        std::memcpy(&rawUid, ptr, 4);
        a.uid = WII_BYTESWAP32(rawUid);
        a.gid = (uint16_t)(((uint16_t)ptr[4] << 8) | ptr[5]);
        a.modes[0] = ptr[70];
        a.modes[1] = ptr[71];
        a.modes[2] = ptr[72];
        a.attr = ptr[73];
        return a;
    }
public:
    std::string nandRoot = "nand";

    std::string MapNandPath(const std::string& wiiPath) const {
        std::string rel = wiiPath;
        for (char& ch : rel) { if (ch == '\\') ch = '/'; }
        while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
        while (!rel.empty() && rel.back() == '/') rel.pop_back();
        return rel.empty() ? nandRoot : (nandRoot + "/" + rel);
    }

    // Crea il database Mii NAND di default se assente o vuoto (non sovrascrive
    // un database esistente valido).
    bool SeedMiiDatabase() {
        std::string hp = MapNandPath("/shared2/menu/FaceLib/RFL_DB.dat");
        std::error_code ec;
        if (std::filesystem::exists(hp, ec) && std::filesystem::file_size(hp, ec) == RFL_DB_SIZE && !ec)
            return true;
        std::filesystem::path p(hp);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        FILE* f = std::fopen(hp.c_str(), "wb");
        if (!f) return false;
        auto db = BuildRflDb({MakeDefaultMii()});
        std::fwrite(db.data(), 1, db.size(), f);
        std::fclose(f);
        return true;
    }

    int32_t Open(const std::string& path, uint32_t) override {
        if (path == "/dev/fs") return 2;
        if (path == "/shared2/menu/FaceLib/RFL_DB.dat") SeedMiiDatabase();
        std::string hp = MapNandPath(path);
        std::error_code ec;
        if (!std::filesystem::exists(hp, ec) || std::filesystem::is_directory(hp, ec)) {
            return -106; // ISFS_ENOENT
        }
        return 2;
    }

    // Helper chiamato da IOSIPCServer quando Open su /title/.. crea l'associazione fd -> hostPath
    void BindHandle(int32_t fd, const std::string& wiiPath) {
        files[fd] = OpenFile{ MapNandPath(wiiPath), 0 };
    }

    int32_t Close(int32_t fd) override { files.erase(fd); return 0; }

    int32_t Read(int32_t fd, uint8_t* dest, uint32_t len) override {
        auto it = files.find(fd);
        if (it != files.end()) {
            std::ifstream f(it->second.hostPath, std::ios::binary);
            if (!f.is_open()) return -106;
            f.seekg(it->second.offset, std::ios::beg);
            f.read(reinterpret_cast<char*>(dest), len);
            int32_t got = (int32_t)f.gcount();
            if (got > 0) it->second.offset += (uint32_t)got;
            return got;
        }
        if (dest && len > 0) std::memset(dest, 0, len);
        return (int32_t)len;
    }

    int32_t Write(int32_t fd, const uint8_t* src, uint32_t len) override {
        auto it = files.find(fd);
        if (it != files.end() && src) {
            std::filesystem::path p(it->second.hostPath);
            std::error_code ec;
            std::filesystem::create_directories(p.parent_path(), ec);
            std::fstream f(it->second.hostPath, std::ios::binary | std::ios::in | std::ios::out);
            if (!f.is_open()) {
                f.open(it->second.hostPath, std::ios::binary | std::ios::out);
            }
            if (!f.is_open()) return -102;
            f.seekp(it->second.offset, std::ios::beg);
            f.write(reinterpret_cast<const char*>(src), len);
            it->second.offset += len;
        }
        return (int32_t)len;
    }

    int32_t Seek(int32_t fd, int32_t offset, int32_t origin) override {
        auto it = files.find(fd);
        if (it != files.end()) {
            std::error_code ec;
            uint64_t fsz = std::filesystem::file_size(it->second.hostPath, ec);
            if (ec) fsz = 0;
            int64_t np = (origin == 0) ? offset : (origin == 1) ? ((int64_t)it->second.offset + offset) : ((int64_t)fsz + offset);
            if (np < 0) np = 0;
            it->second.offset = (uint32_t)np;
            return (int32_t)np;
        }
        return offset;
    }

    int32_t IOCtl(int32_t fd, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        if (out && outLen > 0) std::memset(out, 0, outLen);
        std::error_code ec;
        auto ReadCStr = [](const uint8_t* p, uint32_t maxLen) {
            return p ? std::string(reinterpret_cast<const char*>(p), strnlen(reinterpret_cast<const char*>(p), maxLen)) : std::string();
        };
        if (cmd == 1) { // ISFS_IOCTL_FORMAT
            return 0;
        }
        if (cmd == 2 && out && outLen >= 28) { // ISFS_IOCTL_GETSTATS
            uint32_t* o = reinterpret_cast<uint32_t*>(out);
            o[0] = WII_BYTESWAP32(16384); // blockSize
            o[1] = WII_BYTESWAP32(8000);  // freeBlocks
            o[2] = WII_BYTESWAP32(500);   // usedBlocks
            o[3] = WII_BYTESWAP32(0);     // badBlocks
            o[4] = WII_BYTESWAP32(0);     // reservedBlocks
            o[5] = WII_BYTESWAP32(4000);  // freeInodes
            o[6] = WII_BYTESWAP32(50);    // usedInodes
            return 0;
        }
        if (cmd == 3 && in && inLen >= 76) { // ISFS_IOCTL_CREATEDIR (FSAttrBlock: path @ +6)
            std::string path = ReadCStr(in + 6, 64);
            if (path.empty()) return -101;
            std::string hp = MapNandPath(path);
            if (std::filesystem::exists(hp, ec)) return -105; // ISFS_EEXIST
            std::filesystem::create_directories(hp, ec);
            if (!ec) attrByPath[path] = ParseAttrBlock(in);
            return ec ? -102 : 0;
        }
        if (cmd == 5 && in && inLen >= 76) { // ISFS_IOCTL_SETATTR (FSAttrBlock: path @ +6)
            std::string path = ReadCStr(in + 6, 64);
            if (path.empty()) return -101;
            if (!std::filesystem::exists(MapNandPath(path), ec)) return -106;
            attrByPath[path] = ParseAttrBlock(in);
            return 0;
        }
        if (cmd == 6 && in && inLen >= 64 && out && outLen >= 76) { // ISFS_IOCTL_GETATTR
            std::string path = ReadCStr(in, 64);
            if (path.empty()) return -101;
            std::string hp = MapNandPath(path);
            if (!std::filesystem::exists(hp, ec)) return -106;
            FsAttr fa;
            auto ait = attrByPath.find(path);
            if (ait != attrByPath.end()) fa = ait->second;
            uint32_t uidBe = WII_BYTESWAP32(fa.uid);
            std::memcpy(out, &uidBe, 4);
            out[4] = (uint8_t)(fa.gid >> 8);
            out[5] = (uint8_t)fa.gid;
            std::memcpy(out + 6, path.data(), std::min<size_t>(path.size(), 63));
            out[70] = fa.modes[0]; // ownerPerm
            out[71] = fa.modes[1]; // groupPerm
            out[72] = fa.modes[2]; // otherPerm
            out[73] = fa.attr;     // attr
            return 0;
        }
        if (cmd == 7 && in && inLen >= 64) { // ISFS_IOCTL_DELETE
            std::string path = ReadCStr(in, 64);
            if (path.empty()) return -101;
            std::string hp = MapNandPath(path);
            if (!std::filesystem::exists(hp, ec)) return -106;
            std::filesystem::remove_all(hp, ec);
            return ec ? -102 : 0;
        }
        if (cmd == 8 && in && inLen >= 128) { // ISFS_IOCTL_RENAME
            std::string src = ReadCStr(in, 64);
            std::string dst = ReadCStr(in + 64, 64);
            if (src.empty() || dst.empty()) return -101;
            std::string srcHp = MapNandPath(src);
            std::string dstHp = MapNandPath(dst);
            if (!std::filesystem::exists(srcHp, ec)) return -106;
            std::filesystem::create_directories(std::filesystem::path(dstHp).parent_path(), ec);
            if (std::filesystem::exists(dstHp, ec)) std::filesystem::remove_all(dstHp, ec);
            std::filesystem::rename(srcHp, dstHp, ec);
            return ec ? -102 : 0;
        }
        if (cmd == 9 && in && inLen >= 76) { // ISFS_IOCTL_CREATEFILE (FSAttrBlock: path @ +6)
            std::string path = ReadCStr(in + 6, 64);
            if (path.empty()) return -101;
            std::string hp = MapNandPath(path);
            if (std::filesystem::exists(hp, ec)) return -105; // ISFS_EEXIST
            attrByPath[path] = ParseAttrBlock(in);
            std::filesystem::create_directories(std::filesystem::path(hp).parent_path(), ec);
            std::ofstream f(hp, std::ios::binary);
            return f.is_open() ? 0 : -102;
        }
        if (cmd == 11 && out && outLen >= 8) { // ISFS_IOCTL_GETFILESTATS
            auto it = files.find(fd);
            if (it == files.end()) return -101;
            uint32_t fsz = 0;
            auto s = std::filesystem::file_size(it->second.hostPath, ec);
            if (!ec) fsz = (uint32_t)s;
            uint32_t* o = reinterpret_cast<uint32_t*>(out);
            o[0] = WII_BYTESWAP32(fsz);
            o[1] = WII_BYTESWAP32(it->second.offset);
            return 0;
        }
        if (cmd == 10 && in && inLen >= 76) { // ISFS_IOCTL_SETFILEVERCTRL (stub riuscito, come Dolphin)
            std::string path = ReadCStr(in + 6, 64);
            if (path.empty()) return -101;
            return 0;
        }
        if (cmd == 13) { // ISFS_IOCTL_SHUTDOWN
            return 0;
        }
        return -101; // ISFS_EINVAL
    }

    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        for (uint32_t i = inCount; i < inCount + outCount && i < ptrs.size(); ++i) {
            if (ptrs[i] && lens[i] > 0) std::memset(ptrs[i], 0, lens[i]);
        }
        std::error_code ec;
        if (cmd == 2 && outCount >= 1 && ptrs[inCount] && lens[inCount] >= 28) { // ISFS_IOCTL_GETSTATS
            uint32_t* o = reinterpret_cast<uint32_t*>(ptrs[inCount]);
            o[0] = WII_BYTESWAP32(16384); // blockSize
            o[1] = WII_BYTESWAP32(8000);  // freeBlocks
            o[2] = WII_BYTESWAP32(500);   // usedBlocks
            o[3] = WII_BYTESWAP32(0);     // badBlocks
            o[4] = WII_BYTESWAP32(0);     // reservedBlocks
            o[5] = WII_BYTESWAP32(4000);  // freeInodes
            o[6] = WII_BYTESWAP32(50);    // usedInodes
            return 0;
        }
        if (cmd == 4 && inCount >= 1 && ptrs[0] && lens[0] >= 64) { // ISFS_IOCTL_READDIR
            std::string path(reinterpret_cast<const char*>(ptrs[0]), strnlen(reinterpret_cast<const char*>(ptrs[0]), 64));
            if (path.empty()) return -101;
            std::string hp = MapNandPath(path);
            if (!std::filesystem::exists(hp, ec) || !std::filesystem::is_directory(hp, ec)) return -106;
            std::vector<std::string> names;
            for (const auto& entry : std::filesystem::directory_iterator(hp, ec)) {
                std::string nm = entry.path().filename().string();
                if (nm.size() > 12) nm.resize(12); // ISFS: nomi limitati a 12 caratteri
                names.push_back(nm);
            }
            std::sort(names.begin(), names.end());
            if (inCount >= 2 && outCount >= 2 && ptrs.size() > inCount + 1 && ptrs[1] && lens.size() > 1 && lens[1] >= 4 &&
                ptrs[inCount] && ptrs[inCount + 1] && lens[inCount + 1] >= 4) {
                // Layout (2 in, 2 out): maxCount in in[1], lista in out[0] (13*max byte), conteggio in out[1]
                uint32_t maxCnt = WII_BYTESWAP32(*reinterpret_cast<const uint32_t*>(ptrs[1]));
                if (lens[inCount] < 13u * maxCnt) return -101;
                uint8_t* dst = ptrs[inCount];
                uint32_t off = 0, written = 0;
                for (const auto& nm : names) {
                    if (written >= maxCnt) break;
                    uint32_t slen = (uint32_t)nm.size();
                    std::memset(dst + off, 0, 13);
                    std::memcpy(dst + off, nm.data(), slen);
                    dst[off + slen] = '\0';
                    off += slen + 1;
                    ++written;
                }
                *reinterpret_cast<uint32_t*>(ptrs[inCount + 1]) = WII_BYTESWAP32(written);
            } else if (outCount >= 1 && ptrs.size() > inCount && ptrs[inCount] && lens[inCount] >= 4) {
                // Layout count-only (1 in, 1 out): IOS scrive il numero totale di voci
                *reinterpret_cast<uint32_t*>(ptrs[inCount]) = WII_BYTESWAP32((uint32_t)names.size());
            } else {
                return -101;
            }
            return 0;
        }
        if (cmd == 12 && inCount >= 1 && ptrs[0] && lens[0] >= 64) { // ISFS_IOCTL_GETUSAGE
            std::string path(reinterpret_cast<const char*>(ptrs[0]), strnlen(reinterpret_cast<const char*>(ptrs[0]), 64));
            if (path.empty()) return -101;
            std::string hp = MapNandPath(path);
            if (!std::filesystem::exists(hp, ec)) return -106;
            uint64_t bytes = 0;
            uint32_t inodes = 0;
            if (std::filesystem::is_directory(hp, ec)) {
                inodes = 1;
                for (const auto& entry : std::filesystem::recursive_directory_iterator(hp, ec)) {
                    ++inodes;
                    if (entry.is_regular_file(ec)) bytes += entry.file_size(ec);
                }
            } else {
                inodes = 1;
                bytes = std::filesystem::file_size(hp, ec);
            }
            uint32_t blocks = (uint32_t)((bytes + 16383ull) / 16384ull);
            if (outCount >= 1 && ptrs[inCount] && lens[inCount] >= 4) {
                *reinterpret_cast<uint32_t*>(ptrs[inCount]) = WII_BYTESWAP32(blocks);
            }
            if (outCount >= 2 && ptrs[inCount + 1] && lens[inCount + 1] >= 4) {
                *reinterpret_cast<uint32_t*>(ptrs[inCount + 1]) = WII_BYTESWAP32(inodes);
            }
            return 0;
        }
        if (cmd == 10 || cmd == 13) return 0; // SETFILEVERCTRL / SHUTDOWN anche in forma V
        return -101; // ISFS_EINVAL
    }
};

/// Driver /dev/es: TitleID, viste ticket/TMD (dal disco di gioco o dalla NAND),
/// elenco titoli/contenuti installati, GetDataDir e ioctl di nicchia
/// (GETDEVICEID, GETBOOT2VERSION, GETCONSUMPTION, DIGet*, ticket-from-view).
/// Le viste sono costruite dai blob grezzi (ticket 0x2A4 / TMD) con gli offset
/// reali dei formati firmati; il disco fornisce ticket/TMD della partizione DATA.
class DeviceES : public IOSDevice {
    static constexpr int32_t ES_EINVAL = -1017;
    static constexpr int32_t FS_ENOENT = -106;
    static constexpr uint32_t TICKET_SIZE = 0x2A4;
    static constexpr uint32_t TICKET_VIEW_SIZE = 0xD8;
    static constexpr uint32_t TMD_HEADER_SIZE = 0x1E4;
    static constexpr uint32_t TMD_MAX_SIZE = 0x49E4;

    static uint16_t Rd16(const uint8_t* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
    static uint32_t Rd32(const uint8_t* p) {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    }
    static uint64_t Rd64(const uint8_t* p) { return ((uint64_t)Rd32(p) << 32) | (uint64_t)Rd32(p + 4); }
    static void Wr32(uint8_t* p, uint32_t v) {
        p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
    }
    static void Wr64(uint8_t* p, uint64_t v) { Wr32(p, (uint32_t)(v >> 32)); Wr32(p + 4, (uint32_t)v); }

    uint64_t DiscTitleId() const {
        uint64_t lo = 0x53515658u; // "SQVX" default
        if (disc && disc->isOpen && disc->gameId.size() >= 4) {
            lo = ((uint64_t)(uint8_t)disc->gameId[0] << 24) | ((uint64_t)(uint8_t)disc->gameId[1] << 16) |
                 ((uint64_t)(uint8_t)disc->gameId[2] << 8) | (uint64_t)(uint8_t)disc->gameId[3];
        }
        return (0x00010000ULL << 32) | lo;
    }

    std::string TitleDirRel(uint64_t tid) const {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "/title/%08x/%08x", (uint32_t)(tid >> 32), (uint32_t)tid);
        return buf;
    }

    bool ReadDiscTicket(std::vector<uint8_t>& out) const {
        if (discTicket.size() >= TICKET_SIZE) {
            out.assign(discTicket.begin(), discTicket.begin() + TICKET_SIZE);
            return true;
        }
        if (disc && disc->isOpen && disc->isWiiDisc) {
            out.resize(TICKET_SIZE);
            return disc->ReadDisc(disc->dataPartOffset, out.data(), TICKET_SIZE);
        }
        return false;
    }

    bool ReadDiscTmd(std::vector<uint8_t>& out) const {
        if (!discTmd.empty()) {
            if (discTmd.size() < TMD_HEADER_SIZE) return false;
            out = discTmd;
            return true;
        }
        if (disc && disc->isOpen && disc->isWiiDisc) {
            std::vector<uint8_t> hdr(TMD_HEADER_SIZE);
            if (!disc->ReadDisc(disc->dataPartOffset + 0x2C0, hdr.data(), TMD_HEADER_SIZE)) return false;
            uint32_t num = Rd16(hdr.data() + 0x1DE);
            uint32_t total = TMD_HEADER_SIZE + 36u * num;
            if (total > TMD_MAX_SIZE) return false;
            out.resize(total);
            return disc->ReadDisc(disc->dataPartOffset + 0x2C0, out.data(), total);
        }
        return false;
    }

    static bool ReadWholeFile(const std::string& hostPath, std::vector<uint8_t>& out) {
        std::error_code ec;
        auto sz = std::filesystem::file_size(hostPath, ec);
        if (ec || sz == 0 || sz > (16u * 1024u * 1024u)) return false;
        std::ifstream f(hostPath, std::ios::binary);
        if (!f) return false;
        out.resize((size_t)sz);
        return (bool)f.read(reinterpret_cast<char*>(out.data()), (std::streamsize)out.size());
    }

    bool FindTmdForTitle(uint64_t tid, std::vector<uint8_t>& out) const {
        if (tid == DiscTitleId() && ReadDiscTmd(out)) return true;
        return ReadWholeFile(nandRoot + TitleDirRel(tid) + "/content/title.tmd", out) &&
               out.size() >= TMD_HEADER_SIZE;
    }

    bool FindTicketForTitle(uint64_t tid, std::vector<uint8_t>& out) const {
        if (tid == DiscTitleId() && ReadDiscTicket(out)) return true;
        return ReadWholeFile(nandRoot + TitleDirRel(tid) + "/content/title.tik", out) &&
               out.size() >= TICKET_SIZE;
    }

    // Vista ticket (0xD8): version @+0, ticket_id @+4, device_id @+12, title_id @+16,
    // access_mask @+24, permitted @+28/+32, export @+36, common_key @+37, blocchi @+40/@+88/@+152.
    static std::vector<uint8_t> BuildTicketView(const uint8_t* tik) {
        std::vector<uint8_t> v(TICKET_VIEW_SIZE, 0);
        v[0] = tik[0x1BC];                                  // version
        std::memcpy(v.data() + 4, tik + 0x1D0, 8);          // ticket_id
        std::memcpy(v.data() + 12, tik + 0x1D8, 4);         // device_id
        std::memcpy(v.data() + 16, tik + 0x1DC, 8);         // title_id
        std::memcpy(v.data() + 24, tik + 0x1E4, 2);         // access_mask
        std::memcpy(v.data() + 28, tik + 0x1E8, 4);         // permitted_title_id
        std::memcpy(v.data() + 32, tik + 0x1EC, 4);         // permitted_title_mask
        v[36] = tik[0x1F0];                                 // title_export_allowed
        v[37] = tik[0x1F1];                                 // common_key_index
        std::memcpy(v.data() + 40, tik + 0x1F2, 0x30);      // unknown2
        std::memcpy(v.data() + 88, tik + 0x222, 0x40);      // content_access_permissions
        std::memcpy(v.data() + 152, tik + 0x262, 64);       // time_limits
        return v;
    }

    // Vista TMD: header ridotto (0x58 + title_version + num_contents) + 16 byte per contenuto.
    static std::vector<uint8_t> BuildTmdView(const uint8_t* tmd, size_t sz) {
        if (sz < TMD_HEADER_SIZE) return {};
        uint32_t num = Rd16(tmd + 0x1DE);
        if (sz < (size_t)TMD_HEADER_SIZE + 36ull * num) return {};
        std::vector<uint8_t> v;
        v.reserve(0x5C + 16u * num);
        v.insert(v.end(), tmd + 0x180, tmd + 0x1D8);
        v.insert(v.end(), tmd + 0x1DC, tmd + 0x1E0);
        for (uint32_t i = 0; i < num; ++i) {
            const uint8_t* c = tmd + TMD_HEADER_SIZE + 36ull * i;
            v.insert(v.end(), c, c + 16);
        }
        return v;
    }

    std::vector<uint32_t> StoredContentIds(uint64_t tid, const std::vector<uint8_t>* tmdBytes) const {
        std::vector<uint32_t> ids;
        std::vector<uint8_t> local;
        const std::vector<uint8_t>* src = tmdBytes;
        if (!src && FindTmdForTitle(tid, local)) src = &local;
        std::string dir = nandRoot + TitleDirRel(tid) + "/content";
        std::error_code ec;
        const bool dirExists = std::filesystem::is_directory(dir, ec);
        if (src && src->size() >= TMD_HEADER_SIZE) {
            uint32_t num = Rd16(src->data() + 0x1DE);
            for (uint32_t i = 0; i < num; ++i) {
                size_t off = (size_t)TMD_HEADER_SIZE + 36ull * i;
                if (off + 4 > src->size()) break;
                ids.push_back(Rd32(src->data() + off));
            }
            if (tid == DiscTitleId()) return ids;
            if (!dirExists) return {};
            std::vector<uint32_t> present;
            for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                std::string fn = e.path().filename().string();
                if (fn.size() > 4 && fn.compare(fn.size() - 4, 4, ".app") == 0) fn.resize(fn.size() - 4);
                char* endp = nullptr;
                unsigned long v = std::strtoul(fn.c_str(), &endp, 16);
                if (endp && *endp == '\0' && fn.size() == 8) present.push_back((uint32_t)v);
            }
            std::vector<uint32_t> kept;
            for (uint32_t id : ids)
                if (std::find(present.begin(), present.end(), id) != present.end()) kept.push_back(id);
            return kept;
        }
        if (dirExists) {
            for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                std::string fn = e.path().filename().string();
                if (fn.size() > 4 && fn.compare(fn.size() - 4, 4, ".app") == 0) fn.resize(fn.size() - 4);
                char* endp = nullptr;
                unsigned long v = std::strtoul(fn.c_str(), &endp, 16);
                if (endp && *endp == '\0' && fn.size() == 8) ids.push_back((uint32_t)v);
            }
            std::sort(ids.begin(), ids.end());
        }
        return ids;
    }

    std::vector<uint64_t> ScanTitles(bool ownedOnly) const {
        std::vector<uint64_t> out;
        std::error_code ec;
        std::string base = nandRoot + "/title";
        if (!std::filesystem::is_directory(base, ec)) return out;
        for (const auto& hi : std::filesystem::directory_iterator(base, ec)) {
            if (!hi.is_directory(ec)) continue;
            char* e1 = nullptr;
            unsigned long hiv = std::strtoul(hi.path().filename().string().c_str(), &e1, 16);
            if (!e1 || *e1) continue;
            for (const auto& lo : std::filesystem::directory_iterator(hi.path(), ec)) {
                if (!lo.is_directory(ec)) continue;
                char* e2 = nullptr;
                unsigned long lov = std::strtoul(lo.path().filename().string().c_str(), &e2, 16);
                if (!e2 || *e2) continue;
                if (ownedOnly && !std::filesystem::is_directory(lo.path() / "content", ec)) continue;
                out.push_back((((uint64_t)hiv) << 32) | (uint64_t)lov);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    struct ContentHandle {
        std::string hostPath;
        uint32_t offset = 0;
        bool writable = false;
    };
    std::map<int32_t, ContentHandle> contentHandles;
    uint64_t launchedTid = 0;

    // Stato dell'importazione titolo in corso (ADDTITLE*/ADDCONTENT*).
    bool importActive = false;
    uint64_t importTid = 0;
    std::vector<uint8_t> importTmd;
    bool importContentValid = false;
    uint32_t importContentId = 0;
    std::vector<uint8_t> importBuffer;

    static std::string Hex8(uint32_t v) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%08x", v);
        return buf;
    }

    std::string ContentHostPath(uint64_t tid, uint32_t cid) const {
        return nandRoot + TitleDirRel(tid) + "/content/" + Hex8(cid) + ".app";
    }

    std::string ImportDirRel(uint64_t tid) const {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "/import/%08x/%08x", (uint32_t)(tid >> 32), (uint32_t)tid);
        return buf;
    }

    static bool CanDeleteTitle(uint64_t tid) {
        // IOS non consente di cancellare i titoli di sistema bassi (hi=1, lo<=0x101).
        return (uint32_t)(tid >> 32) != 1u || (uint32_t)tid > 0x101u;
    }

    static bool TmdRecordAt(const uint8_t* tmd, size_t sz, uint32_t index,
                            uint32_t* idOut, uint16_t* typeOut, uint64_t* sizeOut) {
        if (!tmd || sz < TMD_HEADER_SIZE) return false;
        if (index >= Rd16(tmd + 0x1DE)) return false;
        size_t off = (size_t)TMD_HEADER_SIZE + 36ull * index;
        if (off + 36 > sz) return false;
        *idOut = Rd32(tmd + off);
        *typeOut = Rd16(tmd + off + 6);
        *sizeOut = Rd64(tmd + off + 8);
        return true;
    }

    static bool TmdRecordById(const uint8_t* tmd, size_t sz, uint32_t cid,
                              uint32_t* idOut, uint16_t* typeOut, uint64_t* sizeOut) {
        if (!tmd || sz < TMD_HEADER_SIZE) return false;
        uint32_t num = Rd16(tmd + 0x1DE);
        for (uint32_t i = 0; i < num; ++i) {
            uint32_t id = 0; uint16_t ty = 0; uint64_t size = 0;
            if (!TmdRecordAt(tmd, sz, i, &id, &ty, &size)) return false;
            if (id == cid) { *idOut = id; *typeOut = ty; *sizeOut = size; return true; }
        }
        return false;
    }

    static bool WriteWholeFile(const std::string& hostPath, const uint8_t* data, size_t len) {
        std::error_code ec;
        std::filesystem::path p(hostPath);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream f(hostPath, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        if (len && data) f.write(reinterpret_cast<const char*>(data), (std::streamsize)len);
        return (bool)f;
    }

    int32_t ReadContentHandle(ContentHandle& h, uint8_t* dst, uint32_t len) {
        std::ifstream f(h.hostPath, std::ios::binary);
        if (!f) return FS_ENOENT;
        f.seekg(h.offset, std::ios::beg);
        if (len) f.read(reinterpret_cast<char*>(dst), len);
        int32_t got = (int32_t)f.gcount();
        if (got > 0) h.offset += (uint32_t)got;
        return got;
    }

    // Apre (in lettura) il contenuto `index` del TMD del titolo; ritorna il cfd o un errore ES/FS.
    int32_t OpenContentByIndexTid(uint64_t tid, uint32_t index) {
        std::vector<uint8_t> tmd;
        if (!FindTmdForTitle(tid, tmd)) return FS_ENOENT;
        uint32_t cid = 0; uint16_t ctype = 0; uint64_t csize = 0;
        if (!TmdRecordAt(tmd.data(), tmd.size(), index, &cid, &ctype, &csize)) return ES_EINVAL;
        std::string path = ContentHostPath(tid, cid);
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) return FS_ENOENT;
        int32_t fd = 0;
        while (contentHandles.find(fd) != contentHandles.end()) ++fd;
        contentHandles[fd] = ContentHandle{path, 0, false};
        return fd;
    }

public:
    DiscImageReader* disc = nullptr;
    std::string nandRoot = "nand";
    // Seam di iniezione (test): se non vuoti hanno precedenza sui blob letti dal disco.
    std::vector<uint8_t> discTicket;
    std::vector<uint8_t> discTmd;

    int32_t Open(const std::string&, uint32_t) override { return 5; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return 0; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return 0; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return 0; }

    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t*, uint32_t, uint8_t* out, uint32_t outLen) override {
        if (out && outLen > 0) std::memset(out, 0, outLen);
        if ((cmd == 0x07 || cmd == 0x0B) && out && outLen >= 4) { // ES_GetDeviceID (forma IOCtl storica)
            Wr32(out, 0x04030201u);
        } else if ((cmd == 0x20 || cmd == 0x08) && out && outLen >= 8) { // ES_GetTitleId
            Wr64(out, DiscTitleId());
        } else if (cmd == 0x2E && out && outLen >= 4) { // ES_GetBoot2Version
            Wr32(out, 4);
        }
        return 0;
    }

    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        for (uint32_t i = inCount; i < inCount + outCount && i < ptrs.size(); ++i) {
            if (ptrs[i] && lens[i] > 0) std::memset(ptrs[i], 0, lens[i]);
        }
        auto VecIn = [&](uint32_t i) -> const uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        auto VecOut = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        auto VecLen = [&](uint32_t i) -> uint32_t { return i < lens.size() ? lens[i] : 0; };
        uint8_t* out0 = outCount >= 1 ? VecOut(inCount) : nullptr;
        uint32_t out0Len = outCount >= 1 ? VecLen(inCount) : 0;
        const uint8_t* in0 = inCount >= 1 ? VecIn(0) : nullptr;
        const uint64_t discTid = DiscTitleId();
        auto TidIn0 = [&]() -> uint64_t { return (in0 && VecLen(0) >= 8) ? Rd64(in0) : discTid; };

        switch (cmd) {
        case 0x07: // IOCTL_ES_GETDEVICEID
            if (out0 && out0Len >= 4) Wr32(out0, 0x04030201u);
            return 0;
        case 0x0B: { // IOCTL_ES_CLOSECONTENT: in0 cfd (la forma senza input resta GetDeviceID storica)
            if (inCount >= 1 && VecIn(0) && VecLen(0) >= 4) {
                int32_t cfd = (int32_t)Rd32(VecIn(0));
                auto it = contentHandles.find(cfd);
                if (it == contentHandles.end()) return ES_EINVAL;
                contentHandles.erase(it);
                return 0;
            }
            if (out0 && out0Len >= 4) Wr32(out0, 0x04030201u);
            return 0;
        }
        case 0x08: // IOCTL_ES_LAUNCH: fissa il titolo attivo (contesto per OpenActiveTitleContent)
            if (inCount >= 1) {
                launchedTid = (VecIn(0) && VecLen(0) >= 8) ? Rd64(VecIn(0)) : discTid;
                return 0;
            }
            [[fallthrough]];
        case 0x20: // IOCTL_ES_GETTITLEID
            if (out0 && out0Len >= 8) Wr64(out0, launchedTid ? launchedTid : discTid);
            return 0;
        case 0x21: // IOCTL_ES_SETUID: uid dal ticket view, non usato dal nostro modello
            return 0;
        case 0x1D: { // IOCTL_ES_GETTITLEDIR (ES_GetDataDir)
            uint64_t tid = TidIn0();
            char path[48];
            std::snprintf(path, sizeof(path), "/title/%08x/%08x/data",
                          (uint32_t)(tid >> 32), (uint32_t)tid);
            if (out0) {
                uint32_t n = (uint32_t)std::min<size_t>(std::strlen(path), out0Len);
                std::memcpy(out0, path, n);
            }
            std::error_code ec;
            std::filesystem::create_directories(nandRoot + path, ec);
            std::filesystem::create_directories(nandRoot + "/shared2/sys", ec);
            std::filesystem::create_directories(nandRoot + "/tmp", ec);
            return 0;
        }
        case 0x12: { // IOCTL_ES_GETVIEWCNT
            std::vector<uint8_t> tik;
            uint32_t cnt = FindTicketForTitle(TidIn0(), tik) ? 1u : 0u;
            if (out0 && out0Len >= 4) Wr32(out0, cnt);
            return 0;
        }
        case 0x13: { // IOCTL_ES_GETVIEWS
            uint32_t maxViews = (inCount >= 2 && VecIn(1) && VecLen(1) >= 4) ? Rd32(VecIn(1)) : 1u;
            std::vector<uint8_t> tik;
            if (maxViews >= 1 && out0 && out0Len >= 4 && FindTicketForTitle(TidIn0(), tik)) {
                auto view = BuildTicketView(tik.data());
                uint32_t n = (uint32_t)std::min<size_t>(view.size(), out0Len);
                std::memcpy(out0, view.data(), n);
            }
            return 0;
        }
        case 0x14: { // IOCTL_ES_GETTMDVIEWCNT (GetTMDViewSize)
            std::vector<uint8_t> tmd;
            if (!FindTmdForTitle(TidIn0(), tmd)) return FS_ENOENT;
            auto view = BuildTmdView(tmd.data(), tmd.size());
            if (view.empty()) return FS_ENOENT;
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)view.size());
            return 0;
        }
        case 0x15: { // IOCTL_ES_GETTMDVIEWS (GetTMDViews)
            std::vector<uint8_t> tmd;
            if (!FindTmdForTitle(TidIn0(), tmd)) return FS_ENOENT;
            if (inCount >= 2 && VecIn(1) && VecLen(1) >= 4 && out0 && Rd32(VecIn(1)) != out0Len) return ES_EINVAL;
            auto view = BuildTmdView(tmd.data(), tmd.size());
            if (view.empty()) return FS_ENOENT;
            if (out0) {
                uint32_t n = (uint32_t)std::min<size_t>(view.size(), out0Len);
                std::memcpy(out0, view.data(), n);
            }
            return 0;
        }
        case 0x19: { // IOCTL_ES_DIGETTMDVIEWSIZE
            std::vector<uint8_t> local;
            const uint8_t* src = nullptr; size_t srcLen = 0;
            if (in0 && VecLen(0) >= TMD_HEADER_SIZE) { src = in0; srcLen = VecLen(0); }
            else if (ReadDiscTmd(local)) { src = local.data(); srcLen = local.size(); }
            if (!src) return ES_EINVAL;
            auto view = BuildTmdView(src, srcLen);
            if (view.empty()) return ES_EINVAL;
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)view.size());
            return 0;
        }
        case 0x1A: { // IOCTL_ES_DIGETTMDVIEW
            std::vector<uint8_t> local;
            const uint8_t* src = nullptr; size_t srcLen = 0;
            if (in0 && VecLen(0) >= TMD_HEADER_SIZE) { src = in0; srcLen = VecLen(0); }
            else if (ReadDiscTmd(local)) { src = local.data(); srcLen = local.size(); }
            if (!src) return ES_EINVAL;
            auto view = BuildTmdView(src, srcLen);
            if (view.empty()) return ES_EINVAL;
            if (out0) {
                uint32_t n = (uint32_t)std::min<size_t>(view.size(), out0Len);
                std::memcpy(out0, view.data(), n);
            }
            return 0;
        }
        case 0x1B: { // IOCTL_ES_DIGETTICKETVIEW
            std::vector<uint8_t> local;
            const uint8_t* src = nullptr;
            if (in0 && VecLen(0) >= TICKET_SIZE) src = in0;
            else if (ReadDiscTicket(local)) src = local.data();
            if (!src) return ES_EINVAL;
            if (!out0 || out0Len < TICKET_VIEW_SIZE) return ES_EINVAL;
            auto view = BuildTicketView(src);
            std::memcpy(out0, view.data(), TICKET_VIEW_SIZE);
            return 0;
        }
        case 0x39: { // IOCTL_ES_DIGETTMDSIZE
            std::vector<uint8_t> tmd;
            if (!ReadDiscTmd(tmd)) return ES_EINVAL;
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)tmd.size());
            return 0;
        }
        case 0x3A: { // IOCTL_ES_DIGETTMD
            std::vector<uint8_t> tmd;
            if (!ReadDiscTmd(tmd)) return ES_EINVAL;
            if (!out0 || out0Len < tmd.size()) return ES_EINVAL;
            std::memcpy(out0, tmd.data(), tmd.size());
            return 0;
        }
        case 0x34: { // IOCTL_ES_GETSTOREDTMDSIZE
            std::vector<uint8_t> tmd;
            if (!FindTmdForTitle(TidIn0(), tmd)) return FS_ENOENT;
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)tmd.size());
            return 0;
        }
        case 0x35: { // IOCTL_ES_GETSTOREDTMD
            std::vector<uint8_t> tmd;
            if (!FindTmdForTitle(TidIn0(), tmd)) return FS_ENOENT;
            if (!out0 || out0Len < tmd.size()) return ES_EINVAL;
            std::memcpy(out0, tmd.data(), tmd.size());
            return 0;
        }
        case 0x10: { // IOCTL_ES_GETTITLECONTENTSCNT
            uint64_t tid = TidIn0();
            std::vector<uint8_t> tmd;
            bool found = FindTmdForTitle(tid, tmd);
            std::string dir = nandRoot + TitleDirRel(tid) + "/content";
            std::error_code ec;
            if (!found && !std::filesystem::is_directory(dir, ec)) return FS_ENOENT;
            auto ids = StoredContentIds(tid, found ? &tmd : nullptr);
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)ids.size());
            return 0;
        }
        case 0x11: { // IOCTL_ES_GETTITLECONTENTS
            uint64_t tid = TidIn0();
            uint32_t maxCnt = (inCount >= 2 && VecIn(1) && VecLen(1) >= 4) ? Rd32(VecIn(1)) : 0u;
            std::vector<uint8_t> tmd;
            bool found = FindTmdForTitle(tid, tmd);
            auto ids = StoredContentIds(tid, found ? &tmd : nullptr);
            if (out0) {
                uint32_t n = (uint32_t)std::min<size_t>({ids.size(), (size_t)maxCnt, (size_t)(out0Len / 4)});
                for (uint32_t i = 0; i < n; ++i) Wr32(out0 + 4ull * i, ids[i]);
            }
            return 0;
        }
        case 0x32: { // IOCTL_ES_GETSTOREDCONTENTCNT (da TMD passato in input)
            if (!in0 || VecLen(0) < TMD_HEADER_SIZE) return ES_EINVAL;
            std::vector<uint8_t> tmd(in0, in0 + VecLen(0));
            uint64_t tid = Rd64(tmd.data() + 0x18C);
            auto ids = StoredContentIds(tid, &tmd);
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)ids.size());
            return 0;
        }
        case 0x33: { // IOCTL_ES_GETSTOREDCONTENTS (da TMD passato in input)
            if (!in0 || VecLen(0) < TMD_HEADER_SIZE) return ES_EINVAL;
            std::vector<uint8_t> tmd(in0, in0 + VecLen(0));
            uint64_t tid = Rd64(tmd.data() + 0x18C);
            uint32_t maxCnt = (inCount >= 2 && VecIn(1) && VecLen(1) >= 4) ? Rd32(VecIn(1)) : 0u;
            auto ids = StoredContentIds(tid, &tmd);
            if (out0) {
                uint32_t n = (uint32_t)std::min<size_t>({ids.size(), (size_t)maxCnt, (size_t)(out0Len / 4)});
                for (uint32_t i = 0; i < n; ++i) Wr32(out0 + 4ull * i, ids[i]);
            }
            return 0;
        }
        case 0x0C: // IOCTL_ES_GETOWNEDTITLECNT
        case 0x0E: { // IOCTL_ES_GETTITLECNT
            auto titles = ScanTitles(cmd == 0x0C);
            if (out0 && out0Len >= 4) Wr32(out0, (uint32_t)titles.size());
            return 0;
        }
        case 0x0D: // IOCTL_ES_GETOWNEDTITLES
        case 0x0F: { // IOCTL_ES_GETTITLES
            auto titles = ScanTitles(cmd == 0x0D);
            uint32_t maxCnt = (in0 && VecLen(0) >= 4) ? Rd32(in0) : 0u;
            if (out0) {
                uint32_t n = (uint32_t)std::min<size_t>({titles.size(), (size_t)maxCnt, (size_t)(out0Len / 8)});
                for (uint32_t i = 0; i < n; ++i) Wr64(out0 + 8ull * i, titles[i]);
            }
            return 0;
        }
        case 0x24: { // IOCTL_ES_OPENCONTENT: in0 title_id, in1 ticket view (ignorata), in2 indice
            uint64_t tid = TidIn0();
            uint32_t index = (inCount >= 3 && VecIn(2) && VecLen(2) >= 4) ? Rd32(VecIn(2)) : 0u;
            return OpenContentByIndexTid(tid, index);
        }
        case 0x09: { // IOCTL_ES_OPEN_ACTIVE_TITLE_CONTENT: in0 indice del titolo attivo
            uint32_t index = (VecIn(0) && VecLen(0) >= 4) ? Rd32(VecIn(0)) : 0u;
            uint64_t tid = launchedTid ? launchedTid : discTid;
            std::vector<uint8_t> tmd;
            if (!FindTmdForTitle(tid, tmd)) return ES_EINVAL; // nessun titolo attivo
            return OpenContentByIndexTid(tid, index);
        }
        case 0x0A: { // IOCTL_ES_READCONTENT: in0 cfd, out0 buffer -> ritorna i byte letti
            if (!VecIn(0) || VecLen(0) < 4) return ES_EINVAL;
            int32_t cfd = (int32_t)Rd32(VecIn(0));
            auto it = contentHandles.find(cfd);
            if (it == contentHandles.end()) return ES_EINVAL;
            if (!out0 || out0Len == 0) return 0;
            return ReadContentHandle(it->second, out0, out0Len);
        }
        case 0x23: { // IOCTL_ES_SEEKCONTENT: in0 cfd, in1 offset, in2 modo (0 set, 1 cur, 2 end)
            if (!VecIn(0) || VecLen(0) < 4 || inCount < 3 || !VecIn(1) || VecLen(1) < 4 || !VecIn(2) || VecLen(2) < 4)
                return ES_EINVAL;
            int32_t cfd = (int32_t)Rd32(VecIn(0));
            auto it = contentHandles.find(cfd);
            if (it == contentHandles.end()) return ES_EINVAL;
            int32_t off = (int32_t)Rd32(VecIn(1));
            uint32_t mode = Rd32(VecIn(2));
            if (mode > 2) return ES_EINVAL;
            std::error_code ec;
            uint64_t fsz = std::filesystem::file_size(it->second.hostPath, ec);
            if (ec) fsz = 0;
            int64_t np = (mode == 0) ? off : (mode == 1) ? ((int64_t)it->second.offset + off) : ((int64_t)fsz + off);
            if (np < 0) np = 0;
            it->second.offset = (uint32_t)np;
            return (int32_t)np;
        }
        case 0x01: { // IOCTL_ES_ADDTICKET: in0 ticket; certificati in in1/in2 (ignorati)
            if (!VecIn(0) || VecLen(0) < TICKET_SIZE) return ES_EINVAL;
            uint64_t tid = Rd64(VecIn(0) + 0x1DC);
            std::string path = nandRoot + TitleDirRel(tid) + "/content/title.tik";
            return WriteWholeFile(path, VecIn(0), VecLen(0)) ? 0 : ES_EINVAL;
        }
        case 0x2B: { // IOCTL_ES_ADDTMD: in0 TMD -> contesto di importazione
            if (!VecIn(0) || VecLen(0) < TMD_HEADER_SIZE || VecLen(0) > TMD_MAX_SIZE) return ES_EINVAL;
            uint32_t num = Rd16(VecIn(0) + 0x1DE);
            if ((size_t)VecLen(0) < (size_t)TMD_HEADER_SIZE + 36ull * num) return ES_EINVAL;
            importTmd.assign(VecIn(0), VecIn(0) + VecLen(0));
            importTid = Rd64(importTmd.data() + 0x18C);
            return 0;
        }
        case 0x02: { // IOCTL_ES_ADDTITLESTART: in0 TMD, in1 certificati, in2/in3 (ignorati)
            if (importActive) return ES_EINVAL;
            std::vector<uint8_t> tmd;
            if (VecIn(0) && VecLen(0) >= TMD_HEADER_SIZE) tmd.assign(VecIn(0), VecIn(0) + VecLen(0));
            else tmd = importTmd;
            if (tmd.size() < TMD_HEADER_SIZE) return ES_EINVAL;
            uint64_t tid = Rd64(tmd.data() + 0x18C);
            std::vector<uint8_t> tik;
            if (!FindTicketForTitle(tid, tik)) return ES_EINVAL; // serve il ticket (ES_NO_TICKET in IOS)
            std::error_code ec;
            std::filesystem::remove_all(nandRoot + ImportDirRel(tid), ec); // import stale precedente
            if (!WriteWholeFile(nandRoot + ImportDirRel(tid) + "/content/title.tmd", tmd.data(), tmd.size()))
                return ES_EINVAL;
            importActive = true;
            importTid = tid;
            importTmd = tmd;
            importContentValid = false;
            importBuffer.clear();
            return 0;
        }
        case 0x03: { // IOCTL_ES_ADDCONTENTSTART: in0 title_id, in1 content_id
            if (!importActive || importContentValid) return ES_EINVAL;
            importContentId = (VecIn(1) && VecLen(1) >= 4) ? Rd32(VecIn(1)) : 0u;
            importBuffer.clear();
            importContentValid = true;
            return 0;
        }
        case 0x04: { // IOCTL_ES_ADDCONTENTDATA: in0 fd (ignorato), in1 dati
            if (!importContentValid) return ES_EINVAL;
            if (VecIn(1) && VecLen(1)) importBuffer.insert(importBuffer.end(), VecIn(1), VecIn(1) + VecLen(1));
            return 0;
        }
        case 0x05: { // IOCTL_ES_ADDCONTENTFINISH: in0 fd (ignorato)
            // Modello minimo: niente decifratura con title key ne' verifica SHA1;
            // si controlla solo la dimensione rispetto al record TMD.
            if (!importActive || !importContentValid) return ES_EINVAL;
            uint32_t rid = 0; uint16_t rtype = 0; uint64_t rsize = 0;
            bool haveRec = TmdRecordById(importTmd.data(), importTmd.size(), importContentId, &rid, &rtype, &rsize);
            importContentValid = false;
            if (haveRec && rsize != importBuffer.size()) { importBuffer.clear(); return ES_EINVAL; }
            std::string path = nandRoot + ImportDirRel(importTid) + "/content/" + Hex8(importContentId) + ".app";
            bool ok = WriteWholeFile(path, importBuffer.data(), importBuffer.size());
            importBuffer.clear();
            return ok ? 0 : ES_EINVAL;
        }
        case 0x06: { // IOCTL_ES_ADDTITLEFINISH
            if (!importActive || importContentValid) return ES_EINVAL;
            uint64_t tid = importTid;
            // Per i titoli di sistema IOS verifica i contenuti richiesti (non opzionali/condivisi)
            if ((uint32_t)(tid >> 32) == 1u && (uint32_t)tid <= 0x101u) {
                uint32_t num = Rd16(importTmd.data() + 0x1DE);
                for (uint32_t i = 0; i < num; ++i) {
                    uint32_t cid = 0; uint16_t rtype = 0; uint64_t rsz = 0;
                    if (!TmdRecordAt(importTmd.data(), importTmd.size(), i, &cid, &rtype, &rsz)) break;
                    if (rtype & 0x4000) continue; // optional
                    if (rtype & 0x8000) continue; // shared: assunto presente
                    std::error_code ec;
                    std::string p = nandRoot + ImportDirRel(tid) + "/content/" + Hex8(cid) + ".app";
                    if (!std::filesystem::exists(p, ec)) return ES_EINVAL;
                }
            }
            std::error_code ec;
            std::string src = nandRoot + ImportDirRel(tid);
            std::string dst = nandRoot + TitleDirRel(tid);
            if (!std::filesystem::is_directory(src, ec)) return ES_EINVAL;
            // Fusione dello staging in /title (preserva il ticket gia' installato da ADDTICKET)
            for (const auto& e : std::filesystem::recursive_directory_iterator(src, ec)) {
                std::string rel = std::filesystem::relative(e.path(), src, ec).string();
                if (ec) return ES_EINVAL;
                std::filesystem::path target = std::filesystem::path(dst) / rel;
                if (e.is_directory(ec)) {
                    std::filesystem::create_directories(target, ec);
                } else {
                    std::filesystem::create_directories(target.parent_path(), ec);
                    std::filesystem::copy_file(e.path(), target, std::filesystem::copy_options::overwrite_existing, ec);
                }
                if (ec) return ES_EINVAL;
            }
            std::filesystem::remove_all(src, ec);
            if (ec) return ES_EINVAL;
            importActive = false;
            importTid = 0;
            importTmd.clear();
            importBuffer.clear();
            return 0;
        }
        case 0x2F: { // IOCTL_ES_ADDTITLECANCEL
            if (importContentValid) return ES_EINVAL;
            if (importActive) {
                std::error_code ec;
                std::filesystem::remove_all(nandRoot + ImportDirRel(importTid), ec);
            }
            importActive = false;
            importTid = 0;
            importTmd.clear();
            importBuffer.clear();
            return 0;
        }
        case 0x17: { // IOCTL_ES_DELETETITLE: in0 title_id
            if (!VecIn(0) || VecLen(0) < 8) return ES_EINVAL;
            uint64_t tid = Rd64(VecIn(0));
            if (!CanDeleteTitle(tid)) return ES_EINVAL;
            std::string path = nandRoot + TitleDirRel(tid);
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) return FS_ENOENT;
            std::filesystem::remove_all(path, ec);
            return ec ? ES_EINVAL : 0;
        }
        case 0x18: { // IOCTL_ES_DELETETICKET: in0 ticket view
            if (!VecIn(0) || VecLen(0) < TICKET_VIEW_SIZE) return ES_EINVAL;
            uint64_t tid = Rd64(VecIn(0) + 16);
            if (!CanDeleteTitle(tid)) return ES_EINVAL;
            std::string path = nandRoot + TitleDirRel(tid) + "/content/title.tik";
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) return FS_ENOENT;
            std::vector<uint8_t> tik;
            if (ReadWholeFile(path, tik) && tik.size() >= TICKET_SIZE) {
                if (Rd64(tik.data() + 0x1D0) != Rd64(VecIn(0) + 4)) return FS_ENOENT;
            }
            std::filesystem::remove(path, ec);
            return ec ? ES_EINVAL : 0;
        }
        case 0x22: { // IOCTL_ES_DELETETITLECONTENT: in0 title_id (rimuove i contenuti .app)
            if (!VecIn(0) || VecLen(0) < 8) return ES_EINVAL;
            uint64_t tid = Rd64(VecIn(0));
            if (!CanDeleteTitle(tid)) return ES_EINVAL;
            std::string dir = nandRoot + TitleDirRel(tid) + "/content";
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec)) return FS_ENOENT;
            for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                std::string fn = e.path().filename().string();
                if (fn.size() > 4 && fn.compare(fn.size() - 4, 4, ".app") == 0)
                    std::filesystem::remove(e.path(), ec);
            }
            return 0;
        }
        case 0x3E: { // IOCTL_ES_DELETE_CONTENT: in0 title_id, in1 content_id
            if (!VecIn(0) || VecLen(0) < 8 || inCount < 2 || !VecIn(1) || VecLen(1) < 4) return ES_EINVAL;
            uint64_t tid = Rd64(VecIn(0));
            uint32_t cid = Rd32(VecIn(1));
            if (!CanDeleteTitle(tid)) return ES_EINVAL;
            std::vector<uint8_t> tmd;
            if (!FindTmdForTitle(tid, tmd)) return FS_ENOENT;
            uint32_t rid = 0; uint16_t rtype = 0; uint64_t rsize = 0;
            if (!TmdRecordById(tmd.data(), tmd.size(), cid, &rid, &rtype, &rsize)) return ES_EINVAL;
            std::string path = ContentHostPath(tid, cid);
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) return FS_ENOENT;
            std::filesystem::remove(path, ec);
            return ec ? ES_EINVAL : 0;
        }
        case 0x38: { // IOCTL_ES_DELETESHAREDCONTENT: in0 SHA1 (20 byte) -> file in shared2/
            if (!VecIn(0) || VecLen(0) < 20) return ES_EINVAL;
            std::string hex;
            hex.reserve(40);
            for (int i = 0; i < 20; ++i) { char b[4]; std::snprintf(b, sizeof(b), "%02x", VecIn(0)[i]); hex += b; }
            std::error_code ec;
            std::filesystem::remove(nandRoot + "/shared2/" + hex + ".app", ec);
            std::filesystem::remove(nandRoot + "/shared2/" + hex, ec);
            return 0;
        }
        case 0x16: // IOCTL_ES_GETCONSUMPTION: consumo sempre 0 (buffer gia' azzerati)
            return 0;
        case 0x2E: // IOCTL_ES_GETBOOT2VERSION
            if (out0 && out0Len >= 4) Wr32(out0, 4);
            return 0;
        case 0x1E: // IOCTL_ES_GETDEVICECERT: nessun certificato nel nostro NAND virtuale
            return 0;
        case 0x1C: // IOCTL_ES_DIVERIFY
        case 0x3B: // IOCTL_ES_DIVERIFY_WITH_VIEW
            // In Dolphin l'ioctl DIVERIFY ritorna sempre ES_EINVAL (la verifica vera
            // avviene solo internamente in Launch/import, qui non implementata).
            return ES_EINVAL;
        case 0x43: { // IOCTL_ES_GET_TICKET_SIZE_FROM_VIEW
            if (!in0 || VecLen(0) < 24) return ES_EINVAL;
            uint64_t tid = Rd64(in0 + 16);
            std::vector<uint8_t> tik;
            if (!FindTicketForTitle(tid, tik)) return FS_ENOENT;
            if (out0 && out0Len >= 4) Wr32(out0, TICKET_SIZE);
            return 0;
        }
        case 0x40: // IOCTL_ES_GET_V0_TICKET_FROM_VIEW
        case 0x44: { // IOCTL_ES_GET_TICKET_FROM_VIEW
            if (!in0 || VecLen(0) < 24) return ES_EINVAL;
            uint64_t tid = Rd64(in0 + 16);
            std::vector<uint8_t> tik;
            if (!FindTicketForTitle(tid, tik)) return FS_ENOENT;
            if (!out0 || out0Len < TICKET_SIZE) return ES_EINVAL;
            std::memcpy(out0, tik.data(), std::min<size_t>(tik.size(), TICKET_SIZE));
            return 0;
        }
        default:
            return ES_EINVAL;
        }
    }
};


class DeviceGenericStub : public IOSDevice {
public:
    int32_t Open(const std::string&, uint32_t) override { return 3; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t* dest, uint32_t len) override {
        if (dest && len > 0) std::memset(dest, 0, len);
        return (int32_t)len;
    }
    int32_t Write(int32_t, const uint8_t*, uint32_t len) override { return (int32_t)len; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return 0; }
    int32_t IOCtl(int32_t, uint32_t, const uint8_t*, uint32_t, uint8_t* out, uint32_t outLen) override {
        if (out && outLen > 0) std::memset(out, 0, outLen);
        return 0;
    }
    int32_t IOCtlV(int32_t, uint32_t, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        for (uint32_t i = inCount; i < inCount + outCount && i < ptrs.size(); ++i) {
            if (ptrs[i] && lens[i] > 0) std::memset(ptrs[i], 0, lens[i]);
        }
        return 0;
    }
};

namespace WiiStmEvent {
    constexpr uint32_t RESET = 0x00020000u;
    constexpr uint32_t POWER = 0x00000800u;
}

/// Emula /dev/stm/immediate e /dev/stm/eventhook (reset, shutdown, dimming, eventhook asincrono).
class DeviceStm : public IOSDevice {
public:
    static constexpr uint32_t IOCTL_EVENTHOOK     = 0x1000u;
    static constexpr uint32_t IOCTL_HOTRESET      = 0x2001u;
    static constexpr uint32_t IOCTL_HOTRESET_PULL = 0x2002u;
    static constexpr uint32_t IOCTL_SHUTDOWN      = 0x2003u;
    static constexpr uint32_t IOCTL_IDLEMODE      = 0x2004u;
    static constexpr uint32_t IOCTL_RELEASE_EH    = 0x3002u;
    static constexpr uint32_t IOCTL_VI_DIMMING    = 0x5001u;
    static constexpr uint32_t IOCTL_LEDMODE       = 0x6001u;
    static constexpr uint32_t IOCTL_LEDFLASH      = 0x6002u;

    struct PendingEventHook {
        uint32_t reqAddr = 0;
        uint32_t outGuestAddr = 0;
        uint32_t outLen = 0;
        bool active = false;
    };

    std::mutex mtx;
    PendingEventHook pendingEh;
    uint32_t latchedEvent = 0;
    std::atomic<bool> resetHeld{false};
    bool shutdownRequested = false;
    bool hotResetRequested = false;
    uint32_t viDimming = 0;
    uint32_t ledState = 0;
    std::function<void()> onPowerOff;
    std::function<void()> onHotReset;

    int32_t Open(const std::string&, uint32_t) override { return 0; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t* dest, uint32_t len) override {
        if (dest && len > 0) std::memset(dest, 0, len);
        return (int32_t)len;
    }
    int32_t Write(int32_t, const uint8_t*, uint32_t len) override { return (int32_t)len; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return 0; }

    int32_t IOCtl(int32_t, uint32_t ioctlCode, const uint8_t* inBuf, uint32_t inLen,
                  uint8_t* outBuf, uint32_t outLen) override {
        if (outBuf && outLen > 0) std::memset(outBuf, 0, outLen);
        switch (ioctlCode) {
            case IOCTL_HOTRESET:
            case IOCTL_HOTRESET_PULL: {
                resetHeld.store(false, std::memory_order_relaxed);
                hotResetRequested = true;
                auto cb = onHotReset;
                if (cb) cb();
                return 0;
            }
            case IOCTL_SHUTDOWN:
            case IOCTL_IDLEMODE: {
                shutdownRequested = true;
                auto cb = onPowerOff;
                if (cb) cb();
                return 0;
            }
            case IOCTL_VI_DIMMING:
                if (inBuf && inLen >= 4) {
                    uint32_t raw; std::memcpy(&raw, inBuf, 4);
                    viDimming = WII_BYTESWAP32(raw);
                }
                return 0;
            case IOCTL_LEDMODE:
            case IOCTL_LEDFLASH:
                if (inBuf && inLen >= 4) {
                    uint32_t raw; std::memcpy(&raw, inBuf, 4);
                    ledState = WII_BYTESWAP32(raw);
                }
                return 0;
            default:
                return 0;
        }
    }

    int32_t IOCtlV(int32_t, uint32_t, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        for (uint32_t i = inCount; i < inCount + outCount && i < ptrs.size(); ++i) {
            if (ptrs[i] && lens[i] > 0) std::memset(ptrs[i], 0, lens[i]);
        }
        return 0;
    }

    bool HandleEventHook(uint32_t reqAddr, uint32_t outGuestAddr, uint32_t outLen, uint8_t* outHost) {
        std::lock_guard<std::mutex> lk(mtx);
        if (latchedEvent != 0) {
            if (outHost && outLen >= 4) {
                std::memset(outHost, 0, outLen);
                uint32_t be = WII_BYTESWAP32(latchedEvent);
                std::memcpy(outHost, &be, 4);
            }
            latchedEvent = 0;
            return true;
        }
        pendingEh = { reqAddr, outGuestAddr, outLen, true };
        return false;
    }

    uint32_t ReleaseEventHook(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz) {
        std::lock_guard<std::mutex> lk(mtx);
        if (!pendingEh.active) return 0;
        const PendingEventHook eh = pendingEh;
        pendingEh.active = false;
        latchedEvent = 0;
        WriteReply(mem1, m1Sz, mem2, m2Sz, eh, 0u);
        return eh.reqAddr;
    }

    bool TriggerEvent(uint32_t evMask, bool holdReset = false) {
        std::lock_guard<std::mutex> lk(mtx);
        if (evMask == WiiStmEvent::RESET && holdReset) {
            resetHeld.store(true, std::memory_order_relaxed);
        }
        if (!pendingEh.active) {
            if (evMask == WiiStmEvent::RESET || evMask == WiiStmEvent::POWER) {
                latchedEvent |= evMask;
            }
            return false;
        }
        latchedEvent |= evMask;
        return true;
    }

    uint32_t FlushPendingEvent(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz) {
        std::lock_guard<std::mutex> lk(mtx);
        if (!pendingEh.active || latchedEvent == 0) return 0;
        const PendingEventHook eh = pendingEh;
        const uint32_t ev = latchedEvent;
        pendingEh.active = false;
        latchedEvent = 0;
        WriteReply(mem1, m1Sz, mem2, m2Sz, eh, ev);
        return eh.reqAddr;
    }

private:
    static uint8_t* MapPtr(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, uint32_t addr, size_t len) {
        if (addr == 0) return nullptr;
        uint8_t top1 = (addr >> 24) & 0xF8;
        if (top1 == 0x00 || top1 == 0x80 || top1 == 0xC0 || top1 == 0xE0) {
            uint32_t off = addr & (uint32_t)(m1Sz - 1);
            return (mem1 && off + len <= m1Sz) ? (mem1 + off) : nullptr;
        }
        uint8_t top2 = (addr >> 24) & 0xFC;
        if (top2 == 0x10 || top2 == 0x90 || top2 == 0xD0) {
            uint32_t off = addr & (uint32_t)(m2Sz - 1);
            return (mem2 && off + len <= m2Sz) ? (mem2 + off) : nullptr;
        }
        return nullptr;
    }

    static void WriteReply(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz,
                           const PendingEventHook& eh, uint32_t evMask) {
        if (uint8_t* dst = MapPtr(mem1, m1Sz, mem2, m2Sz, eh.outGuestAddr, eh.outLen)) {
            if (eh.outLen > 0) std::memset(dst, 0, eh.outLen);
            if (eh.outLen >= 4) {
                uint32_t be = WII_BYTESWAP32(evMask);
                std::memcpy(dst, &be, 4);
            }
        }
        if (IPCRequest* req = reinterpret_cast<IPCRequest*>(MapPtr(mem1, m1Sz, mem2, m2Sz, eh.reqAddr, sizeof(IPCRequest)))) {
            req->ret = 0;
        }
    }
};

// =============================================================================
// Winsock2 caricato a runtime via LoadLibrary: evita i conflitti di header
// tra winsock.h (v1, incluso da windows.h) e winsock2.h in questa TU.
// =============================================================================
struct WinsockApi {
    using SockT = uintptr_t;
    static constexpr SockT INVALID = ~(SockT)0;
    struct SockAddrIn {
        uint16_t sin_family = 0;
        uint16_t sin_port = 0;
        uint32_t sin_addr = 0;
        uint8_t sin_zero[8]{};
    };
    struct PollFd {
        SockT fd = 0;
        int16_t events = 0;
        int16_t revents = 0;
    };
    struct AddrInfo {
        int32_t ai_flags = 0;
        int32_t ai_family = 0;
        int32_t ai_socktype = 0;
        int32_t ai_protocol = 0;
        size_t ai_addrlen = 0;
        char* ai_canonname = nullptr;
        SockAddrIn* ai_addr = nullptr;
        AddrInfo* ai_next = nullptr;
    };
    struct HostEnt {
        char* h_name = nullptr;
        char** h_aliases = nullptr;
        int16_t h_addrtype = 0;
        int16_t h_length = 0;
        char** h_addr_list = nullptr;
    };

    bool ready = false;
    int (*pWSAStartup)(uint16_t, void*) = nullptr;
    SockT (*pSocket)(int, int, int) = nullptr;
    int (*pCloseSocket)(SockT) = nullptr;
    int (*pBind)(SockT, const void*, int) = nullptr;
    int (*pListen)(SockT, int) = nullptr;
    SockT (*pAccept)(SockT, void*, int*) = nullptr;
    int (*pConnect)(SockT, const void*, int) = nullptr;
    int (*pShutdown)(SockT, int) = nullptr;
    int (*pSendTo)(SockT, const char*, int, int, const void*, int) = nullptr;
    int (*pRecvFrom)(SockT, char*, int, int, void*, int*) = nullptr;
    int (*pSetSockOpt)(SockT, int, int, const char*, int) = nullptr;
    int (*pGetSockOpt)(SockT, int, int, char*, int*) = nullptr;
    int (*pGetSockName)(SockT, void*, int*) = nullptr;
    int (*pGetPeerName)(SockT, void*, int*) = nullptr;
    int (*pIoctlSocket)(SockT, uint32_t, uint32_t*) = nullptr;
    int (*pWSAGetLastError)() = nullptr;
    int (*pWSAPoll)(PollFd*, uint32_t, int) = nullptr;
    int (*pGetAddrInfo)(const char*, const char*, const AddrInfo*, AddrInfo**) = nullptr;
    void (*pFreeAddrInfo)(AddrInfo*) = nullptr;
    HostEnt* (*pGetHostByName)(const char*) = nullptr;

#ifdef _WIN32
    WinsockApi() {
        HMODULE h = LoadLibraryA("ws2_32.dll");
        if (!h) return;
        auto get = [&](const char* name) -> void* { return (void*)GetProcAddress(h, name); };
        pWSAStartup = (decltype(pWSAStartup))get("WSAStartup");
        pSocket = (decltype(pSocket))get("socket");
        pCloseSocket = (decltype(pCloseSocket))get("closesocket");
        pBind = (decltype(pBind))get("bind");
        pListen = (decltype(pListen))get("listen");
        pAccept = (decltype(pAccept))get("accept");
        pConnect = (decltype(pConnect))get("connect");
        pShutdown = (decltype(pShutdown))get("shutdown");
        pSendTo = (decltype(pSendTo))get("sendto");
        pRecvFrom = (decltype(pRecvFrom))get("recvfrom");
        pSetSockOpt = (decltype(pSetSockOpt))get("setsockopt");
        pGetSockOpt = (decltype(pGetSockOpt))get("getsockopt");
        pGetSockName = (decltype(pGetSockName))get("getsockname");
        pGetPeerName = (decltype(pGetPeerName))get("getpeername");
        pIoctlSocket = (decltype(pIoctlSocket))get("ioctlsocket");
        pWSAGetLastError = (decltype(pWSAGetLastError))get("WSAGetLastError");
        pWSAPoll = (decltype(pWSAPoll))get("WSAPoll");
        pGetAddrInfo = (decltype(pGetAddrInfo))get("getaddrinfo");
        pFreeAddrInfo = (decltype(pFreeAddrInfo))get("freeaddrinfo");
        pGetHostByName = (decltype(pGetHostByName))get("gethostbyname");
        if (!pWSAStartup || !pSocket || !pCloseSocket) return;
        static uint8_t wsaBuf[1024];
        ready = (pWSAStartup(0x0202, wsaBuf) == 0);
    }
#else
    inline static thread_local int t_lastErr = 0;

    static int MapErrno(int e) {
        switch (e) {
            case EAGAIN: return 10035;
#if EWOULDBLOCK != EAGAIN
            case EWOULDBLOCK: return 10035;
#endif
            case EINPROGRESS: return 10036;
            case EALREADY: return 10037;
            case ENOTSOCK: return 10038;
            case EDESTADDRREQ: return 10039;
            case EMSGSIZE: return 10040;
            case EPROTOTYPE: return 10041;
            case ENOPROTOOPT: return 10042;
            case EPROTONOSUPPORT: return 10043;
            case EOPNOTSUPP: return 10045;
            case EAFNOSUPPORT: return 10047;
            case EADDRINUSE: return 10048;
            case EADDRNOTAVAIL: return 10049;
            case ENETDOWN: return 10050;
            case ENETUNREACH: return 10051;
            case ECONNABORTED: return 10053;
            case ECONNRESET: return 10054;
            case ENOBUFS: case ENOMEM: return 10055;
            case EISCONN: return 10056;
            case ENOTCONN: return 10057;
            case ETIMEDOUT: return 10060;
            case ECONNREFUSED: return 10061;
            case EHOSTDOWN: return 10064;
            case EHOSTUNREACH: return 10065;
            case EINVAL: return 10022;
            case EFAULT: return 10014;
            case EACCES: return 10013;
            case EMFILE: return 10024;
            case EINTR: return 10004;
            case EBADF: return 10009;
            default: return 10022;
        }
    }
    static int SetErr() { t_lastErr = MapErrno(errno); return -1; }
    static int LxLevel(int level) {
        if (level == 0xFFFF) return SOL_SOCKET;
        return level;
    }
    static int LxOpt(int opt) {
        switch (opt) {
            case 0x0004: return SO_REUSEADDR;
            case 0x0020: return SO_BROADCAST;
            case 0x0080: return SO_LINGER;
            case 0x1001: return SO_SNDBUF;
            case 0x1002: return SO_RCVBUF;
            case 0x1008: return SO_KEEPALIVE;
            case 0x1009: return SO_ERROR;
            default: return opt;
        }
    }
    static void ToSockAddr(const SockAddrIn& in, sockaddr_in& out) {
        std::memset(&out, 0, sizeof(out));
        out.sin_family = (sa_family_t)in.sin_family;
        out.sin_port = in.sin_port;
        std::memcpy(&out.sin_addr, &in.sin_addr, 4);
    }
    static void FromSockAddr(const sockaddr_in& in, SockAddrIn& out) {
        std::memset(&out, 0, sizeof(out));
        out.sin_family = (uint16_t)in.sin_family;
        out.sin_port = in.sin_port;
        std::memcpy(&out.sin_addr, &in.sin_addr, 4);
    }
    static short LxEvents(int16_t ev) {
        short r = 0;
        if (ev & 0x0300) r |= POLLIN;
        if (ev & 0x0400) r |= POLLPRI;
        if (ev & 0x0010) r |= POLLOUT;
        if (ev & 0x0001) r |= POLLERR;
        if (ev & 0x0002) r |= POLLHUP;
        if (ev & 0x0004) r |= POLLNVAL;
        return r;
    }
    static int16_t FromLxEvents(short rev) {
        int16_t r = 0;
        if (rev & (POLLIN | POLLRDNORM | POLLRDBAND)) r |= 0x0100;
        if (rev & POLLPRI) r |= 0x0400;
        if (rev & (POLLOUT | POLLWRNORM | POLLWRBAND)) r |= 0x0010;
        if (rev & POLLERR) r |= 0x0001;
        if (rev & POLLHUP) r |= 0x0002;
        if (rev & POLLNVAL) r |= 0x0004;
        return r;
    }
    static int LxStartup(uint16_t, void*) { return 0; }
    static SockT LxSocket(int af, int type, int prot) {
        const int fd = ::socket(af, type, prot);
        if (fd < 0) { SetErr(); return INVALID; }
        return (SockT)(intptr_t)fd;
    }
    static int LxClose(SockT s) {
        if (::close((int)(intptr_t)s) != 0) return SetErr();
        return 0;
    }
    static int LxBind(SockT s, const void* addr, int len) {
        if (!addr || len < (int)sizeof(SockAddrIn)) { errno = EINVAL; return SetErr(); }
        sockaddr_in sa; ToSockAddr(*static_cast<const SockAddrIn*>(addr), sa);
        if (::bind((int)(intptr_t)s, (const sockaddr*)&sa, sizeof(sa)) != 0) return SetErr();
        return 0;
    }
    static int LxListen(SockT s, int backlog) {
        if (::listen((int)(intptr_t)s, backlog) != 0) return SetErr();
        return 0;
    }
    static SockT LxAccept(SockT s, void* addr, int* len) {
        sockaddr_in sa{}; socklen_t sl = sizeof(sa);
        const int fd = ::accept((int)(intptr_t)s, addr ? (sockaddr*)&sa : nullptr, addr ? &sl : nullptr);
        if (fd < 0) { SetErr(); return INVALID; }
        if (addr) {
            FromSockAddr(sa, *static_cast<SockAddrIn*>(addr));
            if (len) *len = (int)sizeof(SockAddrIn);
        }
        return (SockT)(intptr_t)fd;
    }
    static int LxConnect(SockT s, const void* addr, int len) {
        if (!addr || len < (int)sizeof(SockAddrIn)) { errno = EINVAL; return SetErr(); }
        sockaddr_in sa; ToSockAddr(*static_cast<const SockAddrIn*>(addr), sa);
        if (::connect((int)(intptr_t)s, (const sockaddr*)&sa, sizeof(sa)) != 0) return SetErr();
        return 0;
    }
    static int LxShutdown(SockT s, int how) {
        if (::shutdown((int)(intptr_t)s, how) != 0) return SetErr();
        return 0;
    }
    static int LxSendTo(SockT s, const char* buf, int len, int flags, const void* addr, int alen) {
        sockaddr_in sa{};
        const sockaddr* sap = nullptr;
        if (addr && alen >= (int)sizeof(SockAddrIn)) {
            ToSockAddr(*static_cast<const SockAddrIn*>(addr), sa);
            sap = (const sockaddr*)&sa;
        }
        const ssize_t r = ::sendto((int)(intptr_t)s, buf, (size_t)len, flags, sap, sap ? sizeof(sa) : 0);
        if (r < 0) return SetErr();
        return (int)r;
    }
    static int LxRecvFrom(SockT s, char* buf, int len, int flags, void* addr, int* alen) {
        sockaddr_in sa{}; socklen_t sl = sizeof(sa);
        const ssize_t r = ::recvfrom((int)(intptr_t)s, buf, (size_t)len, flags,
                                     addr ? (sockaddr*)&sa : nullptr, addr ? &sl : nullptr);
        if (r < 0) return SetErr();
        if (addr) {
            FromSockAddr(sa, *static_cast<SockAddrIn*>(addr));
            if (alen) *alen = (int)sizeof(SockAddrIn);
        }
        return (int)r;
    }
    static int LxSetSockOpt(SockT s, int level, int opt, const char* val, int len) {
        if (::setsockopt((int)(intptr_t)s, LxLevel(level), LxOpt(opt), val, (socklen_t)len) != 0) return SetErr();
        return 0;
    }
    static int LxGetSockOpt(SockT s, int level, int opt, char* val, int* len) {
        socklen_t sl = len ? (socklen_t)*len : 0;
        if (::getsockopt((int)(intptr_t)s, LxLevel(level), LxOpt(opt), val, &sl) != 0) return SetErr();
        if (len) *len = (int)sl;
        if (opt == 0x1009 && val && sl >= sizeof(int)) {
            int soErr = 0;
            std::memcpy(&soErr, val, sizeof(soErr));
            const int wsa = soErr ? MapErrno(soErr) : 0;
            std::memcpy(val, &wsa, sizeof(wsa));
        }
        return 0;
    }
    static int LxGetSockName(SockT s, void* addr, int* len) {
        sockaddr_in sa{}; socklen_t sl = sizeof(sa);
        if (::getsockname((int)(intptr_t)s, (sockaddr*)&sa, &sl) != 0) return SetErr();
        if (addr) FromSockAddr(sa, *static_cast<SockAddrIn*>(addr));
        if (len) *len = (int)sizeof(SockAddrIn);
        return 0;
    }
    static int LxGetPeerName(SockT s, void* addr, int* len) {
        sockaddr_in sa{}; socklen_t sl = sizeof(sa);
        if (::getpeername((int)(intptr_t)s, (sockaddr*)&sa, &sl) != 0) return SetErr();
        if (addr) FromSockAddr(sa, *static_cast<SockAddrIn*>(addr));
        if (len) *len = (int)sizeof(SockAddrIn);
        return 0;
    }
    static int LxIoctlSocket(SockT s, uint32_t cmd, uint32_t* arg) {
        const int fd = (int)(intptr_t)s;
        if (cmd == 0x8004667Eu) { // FIONBIO
            int v = (arg && *arg) ? 1 : 0;
            if (::ioctl(fd, FIONBIO, &v) != 0) return SetErr();
            return 0;
        }
        if (cmd == 0x4004667Fu) { // FIONREAD
            int avail = 0;
            if (::ioctl(fd, FIONREAD, &avail) != 0) return SetErr();
            if (arg) *arg = (uint32_t)avail;
            return 0;
        }
        errno = EINVAL;
        return SetErr();
    }
    static int LxGetLastError() { return t_lastErr; }
    static int LxPoll(PollFd* fds, uint32_t nfds, int timeout) {
        std::vector<pollfd> pf(nfds);
        for (uint32_t i = 0; i < nfds; ++i) {
            pf[i].fd = (int)(intptr_t)fds[i].fd;
            pf[i].events = LxEvents(fds[i].events);
            pf[i].revents = 0;
        }
        const int r = ::poll(pf.data(), (nfds_t)nfds, timeout);
        if (r < 0) return SetErr();
        for (uint32_t i = 0; i < nfds; ++i) fds[i].revents = FromLxEvents(pf[i].revents);
        return r;
    }
    static int LxGetAddrInfo(const char* node, const char* service, const AddrInfo* hints, AddrInfo** out) {
        if (!out) { errno = EINVAL; return 10022; }
        *out = nullptr;
        addrinfo h{};
        const addrinfo* hp = nullptr;
        if (hints) {
            h.ai_flags = hints->ai_flags;
            h.ai_family = hints->ai_family;
            h.ai_socktype = hints->ai_socktype;
            h.ai_protocol = hints->ai_protocol;
            hp = &h;
        }
        addrinfo* res = nullptr;
        const int rc = ::getaddrinfo(node, service, hp, &res);
        if (rc != 0) { t_lastErr = 10022; return rc; }
        AddrInfo* head = nullptr;
        AddrInfo** tail = &head;
        for (addrinfo* it = res; it; it = it->ai_next) {
            auto* e = static_cast<AddrInfo*>(std::calloc(1, sizeof(AddrInfo)));
            if (!e) continue;
            e->ai_flags = it->ai_flags;
            e->ai_family = it->ai_family;
            e->ai_socktype = it->ai_socktype;
            e->ai_protocol = it->ai_protocol;
            e->ai_addrlen = it->ai_addrlen;
            if (it->ai_canonname) e->ai_canonname = strdup(it->ai_canonname);
            if (it->ai_addr && it->ai_addrlen >= (socklen_t)sizeof(sockaddr_in)) {
                e->ai_addr = static_cast<SockAddrIn*>(std::calloc(1, sizeof(SockAddrIn)));
                if (e->ai_addr) FromSockAddr(*reinterpret_cast<const sockaddr_in*>(it->ai_addr), *e->ai_addr);
            }
            *tail = e;
            tail = &e->ai_next;
        }
        ::freeaddrinfo(res);
        *out = head;
        return 0;
    }
    static void LxFreeAddrInfo(AddrInfo* p) {
        while (p) {
            AddrInfo* next = p->ai_next;
            std::free(p->ai_addr);
            std::free(p->ai_canonname);
            std::free(p);
            p = next;
        }
    }
    static HostEnt* LxGetHostByName(const char* name) {
        static thread_local HostEnt t_hostEnt{};
        hostent* h = ::gethostbyname(name);
        if (!h) { t_lastErr = 11001; return nullptr; }
        t_hostEnt.h_name = h->h_name;
        t_hostEnt.h_aliases = h->h_aliases;
        t_hostEnt.h_addrtype = (int16_t)h->h_addrtype;
        t_hostEnt.h_length = (int16_t)h->h_length;
        t_hostEnt.h_addr_list = h->h_addr_list;
        return &t_hostEnt;
    }
    WinsockApi() {
        pWSAStartup = &LxStartup;
        pSocket = &LxSocket;
        pCloseSocket = &LxClose;
        pBind = &LxBind;
        pListen = &LxListen;
        pAccept = &LxAccept;
        pConnect = &LxConnect;
        pShutdown = &LxShutdown;
        pSendTo = &LxSendTo;
        pRecvFrom = &LxRecvFrom;
        pSetSockOpt = &LxSetSockOpt;
        pGetSockOpt = &LxGetSockOpt;
        pGetSockName = &LxGetSockName;
        pGetPeerName = &LxGetPeerName;
        pIoctlSocket = &LxIoctlSocket;
        pWSAGetLastError = &LxGetLastError;
        pWSAPoll = &LxPoll;
        pGetAddrInfo = &LxGetAddrInfo;
        pFreeAddrInfo = &LxFreeAddrInfo;
        pGetHostByName = &LxGetHostByName;
        ready = true;
    }
#endif

    static const WinsockApi& Get() {
        static WinsockApi api;
        return api;
    }
};

inline uint32_t SysRd32(const uint8_t* p) {
    if (!p) return 0;
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return WII_BYTESWAP32(v);
}
inline void SysWr32(uint8_t* p, uint32_t v) {
    if (!p) return;
    uint32_t b = WII_BYTESWAP32(v);
    std::memcpy(p, &b, 4);
}
inline uint16_t SysRd16(const uint8_t* p) {
    if (!p) return 0;
    uint16_t v = 0;
    std::memcpy(&v, p, 2);
    return WII_BYTESWAP16(v);
}
inline void SysWr16(uint8_t* p, uint16_t v) {
    if (!p) return;
    uint16_t b = WII_BYTESWAP16(v);
    std::memcpy(p, &b, 2);
}
inline int64_t SysRd64(const uint8_t* p) {
    if (!p) return 0;
    uint64_t v = 0;
    std::memcpy(&v, p, 8);
    return (int64_t)WII_BYTESWAP64(v);
}

// =============================================================================
// /dev/sdio: slot SD frontale. Protocollo = registri host controller + comandi
// SD (CMD0/2/3/7/8/9/10/16/17/18/24/25, ACMD) su immagine host `sd.img`.
// Layout comandi/risposte e CSD generati come in Dolphin SDIOSlot0.
// =============================================================================
class DeviceSdio : public IOSDevice {
public:
    enum : uint32_t {
        CARD_NOT_EXIST = 0,
        CARD_INSERTED = 0x1,
        CARD_LOCKED = 0x4,
        CARD_INITIALIZED = 0x10000,
        CARD_SDHC = 0x100000,
    };
    std::string imagePath = "sd.img";
    bool allowWrites = true;
    FILE* card = nullptr;
    bool inserted = false;
    bool protocolV2 = false;
    uint32_t blockLen = 0;
    uint32_t busWidth = 0;
    uint32_t regs[0x80]{};

    ~DeviceSdio() override { if (card) std::fclose(card); }

    uint64_t CardSize() const {
        std::error_code ec;
        auto sz = std::filesystem::file_size(imagePath, ec);
        return ec ? 0 : (uint64_t)sz;
    }

    void OpenInternal() {
        if (card) return;
        card = std::fopen(imagePath.c_str(), "r+b");
        if (!card) {
            card = std::fopen(imagePath.c_str(), "w+b");
            if (card) {
                constexpr uint64_t kSize = 128ull * 1024 * 1024;
                std::fseek(card, (long)(kSize - 1), SEEK_SET);
                uint8_t z = 0;
                std::fwrite(&z, 1, 1, card);
                std::fseek(card, 0, SEEK_SET);
            }
        }
        inserted = card != nullptr;
    }

    uint32_t ComputeStatus() const {
        if (!inserted || !card) return CARD_NOT_EXIST;
        uint32_t st = CARD_INSERTED;
        if (CardSize() <= 0x80000000ull) st |= CARD_INITIALIZED;
        else st |= CARD_SDHC | CARD_INITIALIZED;
        if (!allowWrites) st |= CARD_LOCKED;
        return st;
    }

    uint32_t GetOCR() const {
        uint32_t ocr = 0x00FF8000u;
        const uint32_t st = ComputeStatus();
        if (st & CARD_INITIALIZED) ocr |= 0x80000000u;
        if (st & CARD_SDHC) ocr |= 0x40000000u;
        return ocr;
    }

    int32_t Open(const std::string&, uint32_t) override {
        OpenInternal();
        std::memset(regs, 0, sizeof(regs));
        return 0;
    }
    int32_t Close(int32_t) override {
        if (card) { std::fclose(card); card = nullptr; }
        blockLen = 0;
        busWidth = 0;
        return 0;
    }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return -1; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return -1; }

    static int& SdioLogCount() { static int n = 0; return n; }
    void SdioLog(const std::string& s) {
        if (SdioLogCount() >= 400) return;
        ++SdioLogCount();
        Log("[SDIO] " + s);
    }

    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        if (out && outLen > 0) std::memset(out, 0, outLen);
        switch (cmd) {
            case 0x01: { // WRITEHCR
                if (!in || inLen < 24) return -1;
                uint32_t reg = SysRd32(in);
                uint32_t val = SysRd32(in + 16);
                if (reg >= 0x80u) return 0;
                if (reg == 0x2C && (val & 1u)) regs[reg] = val | 2u;
                else if (reg == 0x2F && val) regs[reg] = 0;
                else regs[reg] = val;
                SdioLog("WRITEHCR reg=" + HexStr(reg) + " size=" + std::to_string(SysRd32(in + 12)) +
                        " val=" + HexStr(val) + " -> stored=" + HexStr(regs[reg]));
                return 0;
            }
            case 0x02: { // READHCR
                if (!in || inLen < 24) return -1;
                uint32_t reg = SysRd32(in);
                if (reg < 0x80u) SysWr32(out, regs[reg]);
                SdioLog("READHCR reg=" + HexStr(reg) + " -> " + HexStr(reg < 0x80u ? regs[reg] : 0));
                return 0;
            }
            case 0x04: { // RESETCARD
                uint32_t st = ComputeStatus();
                SysWr32(out, st);
                SdioLog("RESETCARD -> status=" + HexStr(st));
                return 0;
            }
            case 0x06: { // SETCLK
                SdioLog("SETCLK val=" + std::to_string(in ? SysRd32(in) : 0));
                return 0;
            }
            case 0x07: {                                        // SENDCMD
                int32_t r = ExecuteCommand(in, inLen, nullptr, 0, out, outLen);
                // Come Dolphin: reply immediata con l'evento (1/2); gli errori
                // di comando viaggiano nella response word, non nel ret IPC.
                return (r == 1 || r == 2) ? r : 0;
            }
            case 0x0B: { // GETSTATUS
                uint32_t st = ComputeStatus();
                SysWr32(out, st);
                SdioLog("GETSTATUS -> status=" + HexStr(st));
                return 0;
            }
            case 0x0C: { // GETOCR
                uint32_t ocr = GetOCR();
                SysWr32(out, ocr);
                SdioLog("GETOCR -> ocr=" + HexStr(ocr));
                return 0;
            }
            default:
                SdioLog("IOCtl cmd=" + HexStr(cmd) + " inLen=" + std::to_string(inLen) +
                        " outLen=" + std::to_string(outLen) + " (default 0)");
                return 0;
        }
    }

    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        if (cmd != 0x07) {
            SdioLog("IOCtlV cmd=" + HexStr(cmd) + " in=" + std::to_string(inCount) +
                    " out=" + std::to_string(outCount) + " (default 0)");
            return 0;
        }
        if (inCount < 1 || outCount < 1 || ptrs.size() < inCount + outCount) return 0;
        uint8_t* out = ptrs[inCount];
        uint32_t outLen = lens[inCount];
        if (out && outLen > 0) std::memset(out, 0, outLen);
        uint8_t* rw = (inCount > 1) ? ptrs[1] : nullptr;
        uint32_t rwLen = (inCount > 1) ? lens[1] : 0;
        return ExecuteCommand(ptrs[0], lens[0], rw, rwLen, out, outLen);
    }

private:
    std::array<uint32_t, 4> GetCsdV1() const {
        uint64_t size = CardSize();
        uint32_t readBlLen = 9;
        uint32_t cSizeMult = 0;
        while (size > 4096) {
            size >>= 1;
            if (++cSizeMult > 7 + 2 + readBlLen && ++readBlLen > 15) {
                size = 4096;
                cSizeMult = 7 + 2 + readBlLen;
            }
        }
        cSizeMult -= 2 + readBlLen;
        --size;
        const uint32_t cSize = (uint32_t)size;
        return {{0x000007F0u,
                 0x035B5080u | (readBlLen << 8) | (cSize >> 10),
                 0x003FFC7Fu | (cSize << 22) | (cSizeMult << 7),
                 0x80040040u | (readBlLen << 18)}};
    }

    std::array<uint32_t, 4> GetCsdV2() const {
        const uint64_t size = CardSize();
        const uint32_t cSize = (uint32_t)(size / (512 * 1024) - 1);
        return {{0x00400E00u, 0x5A5F5900u, 0x0000007Fu | (cSize << 8), 0x800A4000u}};
    }

    uint64_t AddressFromRequest(uint32_t arg) const {
        uint64_t a = arg;
        if (ComputeStatus() & CARD_SDHC) a *= 512;
        return a;
    }

    // Restituisce 0 = OK, -10 = locked (come Dolphin RET_LOCKED), 1/2 = evento insert/remove.
    int32_t ExecuteCommand(const uint8_t* in, uint32_t inLen, uint8_t* rw, uint32_t rwLen, uint8_t* out, uint32_t outLen) {
        if (!in || inLen < 36) return -1;
        const uint32_t command = SysRd32(in + 0);
        const uint32_t cmdType = SysRd32(in + 4);
        const uint32_t rspType = SysRd32(in + 8);
        const uint32_t arg = SysRd32(in + 12);
        const uint32_t blocks = SysRd32(in + 16);
        const uint32_t bsize = SysRd32(in + 20);
        const uint32_t addrField = SysRd32(in + 24);
        const uint32_t isDma = SysRd32(in + 28);

        auto resp = [&](uint32_t v, int word) {
            if (out && outLen >= (uint32_t)(word + 1) * 4u) SysWr32(out + word * 4, v);
        };
        auto logCmd = [&](const char* tag, int32_t r) {
            uint32_t r0 = (out && outLen >= 4) ? SysRd32(out) : 0;
            uint32_t r1 = (out && outLen >= 8) ? SysRd32(out + 4) : 0;
            uint32_t r2 = (out && outLen >= 12) ? SysRd32(out + 8) : 0;
            uint32_t r3 = (out && outLen >= 16) ? SysRd32(out + 12) : 0;
            SdioLog(std::string(tag) + " cmd=" + HexStr(command) + " type=" + std::to_string(cmdType) +
                    " rsp=" + std::to_string(rspType) + " arg=" + HexStr(arg) +
                    " blk=" + std::to_string(blocks) + " bsz=" + std::to_string(bsize) +
                    " addr=" + HexStr(addrField) + " dma=" + std::to_string(isDma) +
                    " rwLen=" + std::to_string(rwLen) + " outLen=" + std::to_string(outLen) +
                    " -> ret=" + std::to_string(r) + " rsp=[" + HexStr(r0) + "," + HexStr(r1) + "," +
                    HexStr(r2) + "," + HexStr(r3) + "]");
        };

        int32_t ret = 0;
        switch (command) {
            case 0x00: resp(0x00, 0); break;                                   // GO_IDLE_STATE
            case 0x03: resp(0x9F62, 0); break;                                 // SEND_RELATIVE_ADDR
            case 0x07: resp((arg >> 16) ? 0x700 : 0x900, 0); break;            // SELECT_CARD
            case 0x08: protocolV2 = true; resp(arg, 0); break;                 // SEND_IF_COND
            case 0x09: {                                                       // SEND_CSD
                auto csd = protocolV2 ? GetCsdV2() : GetCsdV1();
                resp(csd[0], 3); resp(csd[1], 2); resp(csd[2], 1); resp(csd[3], 0);
                break;
            }
            case 0x02: case 0x0A:                                              // (ALL_)SEND_CID
                resp(0x00D0444Fu, 3); resp(0x4C504849u, 2); resp(0x4E430403u, 1); resp(0xAC68006Bu, 0);
                break;
            case 0x10: blockLen = arg; resp(0x900, 0); break;                  // SET_BLOCKLEN
            case 0x37: resp(0x920, 0); break;                                  // APP_CMD_NEXT
            case 0x06: busWidth = arg & 3u; resp(0x920, 0); break;             // ACMD_SETBUSWIDTH
            case 0x29: resp(GetOCR(), 0); break;                               // ACMD_SENDOPCOND
            case 0x12: {                                                       // READ_MULTIPLE_BLOCK
                const uint32_t size = bsize * blocks;
                uint8_t* dst = rw;
                if (!dst && addrField) dst = TranslateGuest(addrField, size);
                if (!card || !dst) { ret = -1; break; }
                if (std::fseek(card, (long)AddressFromRequest(arg), SEEK_SET) != 0) { ret = -1; break; }
                if (std::fread(dst, 1, size, card) != size) { ret = -1; break; }
                resp(0x900, 0);
                break;
            }
            case 0x19: {                                                       // WRITE_MULTIPLE_BLOCK
                if (!allowWrites) { resp(0x900, 0); ret = -10; break; }
                const uint32_t size = bsize * blocks;
                const uint8_t* src = rw;
                if (!src && addrField) src = TranslateGuest(addrField, size);
                if (!card || !src) { ret = -1; break; }
                if (std::fseek(card, (long)AddressFromRequest(arg), SEEK_SET) != 0) { ret = -1; break; }
                if (std::fwrite(src, 1, size, card) != size) { ret = -1; break; }
                std::fflush(card);
                resp(0x900, 0);
                break;
            }
            case 0x40: ret = inserted ? 1 : 2; logCmd("SENDCMD", ret); return ret; // EVENT_REGISTER
            case 0x41: ret = 0; logCmd("SENDCMD", ret); return ret;                // EVENT_UNREGISTER
            default: logCmd("SENDCMD?", ret); return 0;
        }
        logCmd("SENDCMD", ret);
        return ret;
    }
};

// =============================================================================
// /dev/net/ip/top: stack socket IOS (SO) su Winsock host. Operazioni sincrone
// con attese limitate (1 s, connect 5 s) al posto delle op async di Dolphin.
// =============================================================================
class DeviceNetIPTop : public IOSDevice {
public:
    enum : int32_t {
        SO_E2BIG = 1, SO_EACCES = 2, SO_EADDRINUSE = 3, SO_EADDRNOTAVAIL = 4, SO_EAFNOSUPPORT = 5,
        SO_EAGAIN = 6, SO_EALREADY = 7, SO_EBADF = 8, SO_ECONNABORTED = 13, SO_ECONNREFUSED = 14,
        SO_ECONNRESET = 15, SO_EFAULT = 21, SO_EHOSTUNREACH = 23, SO_EINPROGRESS = 26, SO_EINVAL = 28,
        SO_EISCONN = 30, SO_EMFILE = 33, SO_ENAMETOOLONG = 37, SO_ENETDOWN = 38, SO_ENETUNREACH = 40,
        SO_ENOBUFS = 42, SO_ENOMEM = 49, SO_ENOTCONN = 56, SO_ENOTSOCK = 59, SO_ETIMEDOUT = 76,
    };
    static constexpr int MAX_FD = 24;

    struct Sock {
        WinsockApi::SockT host = WinsockApi::INVALID;
        bool nonBlock = false;
        int type = 0;
        bool valid = false;
    };
    Sock socks[MAX_FD]{};
    int32_t lastError = 0;

    DeviceNetIPTop() { (void)WinsockApi::Get(); }

    void CleanSockets() {
        auto& api = WinsockApi::Get();
        if (api.ready)
            for (auto& s : socks)
                if (s.valid) api.pCloseSocket(s.host);
        for (auto& s : socks) s = Sock{};
        lastError = 0;
    }

    int32_t Open(const std::string&, uint32_t) override { return 0; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return -1; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return -1; }

    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        auto& api = WinsockApi::Get();
        if (!api.ready) return -SO_ENOBUFS;
        auto Rd = [&](size_t off) -> uint32_t { return (in && inLen >= off + 4) ? SysRd32(in + off) : 0; };
        switch (cmd) {
            case 31: return 0; // IOCTL_SO_INITINTERFACE
            case 15: return NewSocket((int)Rd(0), (int)Rd(4), (int)Rd(8)); // SOCKET
            case 48: { // ICMPSOCKET
                WinsockApi::SockT s = api.pSocket(2, 3, 1);
                if (s == WinsockApi::INVALID) return MapHostError(api.pWSAGetLastError(), false);
                SetNonBlockHost(s);
                return AllocFd(s, 3);
            }
            case 3: case 51: return CloseSocket((int32_t)Rd(0)); // CLOSE / ICMPCLOSE
            case 14: { // SHUTDOWN
                int32_t fd = (int32_t)Rd(0);
                uint32_t how = Rd(4);
                if (how > 2) return -SO_EINVAL;
                Sock* s = GetSock(fd);
                if (!s) return -SO_EBADF;
                if (s->type == 2) return 0; // UDP: no-op su hardware
                return MapRet(api.pShutdown(s->host, (int)how), false);
            }
            case 10: { // LISTEN
                Sock* s = GetSock((int32_t)Rd(0));
                if (!s) return -SO_EBADF;
                return MapRet(api.pListen(s->host, (int)Rd(4)), false);
            }
            case 2: { // BIND
                Sock* s = GetSock((int32_t)Rd(0));
                if (!s) return -SO_EBADF;
                WinsockApi::SockAddrIn a;
                if (!ParseWiiAddr(in ? in + 8 : nullptr, a)) return -SO_EFAULT;
                return MapRet(api.pBind(s->host, &a, (int)sizeof(a)), false);
            }
            case 4: { // CONNECT
                Sock* s = GetSock((int32_t)Rd(0));
                if (!s) return -SO_EBADF;
                WinsockApi::SockAddrIn a;
                if (!ParseWiiAddr(in ? in + 8 : nullptr, a)) return -SO_EFAULT;
                return ConnectSock(*s, a);
            }
            case 1: { // ACCEPT
                Sock* s = GetSock((int32_t)Rd(0));
                if (!s) return -SO_EBADF;
                WinsockApi::SockAddrIn peer{};
                int plen = (int)sizeof(peer);
                WinsockApi::SockT ns = api.pAccept(s->host, outLen > 0 ? (void*)&peer : nullptr, outLen > 0 ? &plen : nullptr);
                if (ns == WinsockApi::INVALID && api.pWSAGetLastError() == 10035 && !s->nonBlock) {
                    if (PollOne(s->host, 0x0100, 1000)) {
                        plen = (int)sizeof(peer);
                        ns = api.pAccept(s->host, outLen > 0 ? (void*)&peer : nullptr, outLen > 0 ? &plen : nullptr);
                    }
                }
                if (ns == WinsockApi::INVALID) return MapHostError(api.pWSAGetLastError(), false);
                SetNonBlockHost(ns);
                int32_t nfd = AllocFd(ns, s->type);
                if (nfd < 0) { api.pCloseSocket(ns); return -SO_EMFILE; }
                if (out && outLen >= 8) WriteWiiAddr(out, peer, 8);
                lastError = nfd;
                return nfd;
            }
            case 5: { // FCNTL
                Sock* s = GetSock((int32_t)Rd(0));
                if (!s) return -SO_EBADF;
                uint32_t fcmd = Rd(4);
                if (fcmd == 3) return s->nonBlock ? 4 : 0;      // F_GETFL
                if (fcmd == 4) { s->nonBlock = (Rd(8) & 4u) != 0; return 0; } // F_SETFL
                return 0;
            }
            case 6: case 7: { // GETPEERNAME / GETSOCKNAME
                Sock* s = GetSock((int32_t)Rd(0));
                if (!s) return -SO_EBADF;
                WinsockApi::SockAddrIn sa{};
                int slen = (int)sizeof(sa);
                int r = (cmd == 6) ? api.pGetPeerName(s->host, &sa, &slen) : api.pGetSockName(s->host, &sa, &slen);
                if (r != 0) return MapHostError(api.pWSAGetLastError(), false);
                if (out && outLen > 0) out[0] = (uint8_t)std::min<uint32_t>(outLen, 16);
                if (out && outLen > 1) out[1] = (cmd == 6) ? 2 : (uint8_t)(sa.sin_family & 0xFFu);
                if (out && outLen > 2) {
                    uint32_t n = std::min<uint32_t>(14, outLen - 2);
                    std::memcpy(out + 2, (const uint8_t*)&sa + 2, n);
                }
                return 0;
            }
            case 8: { // GETSOCKOPT (struttura in outBuf, come Dolphin)
                if (!out || outLen < 16) return -SO_EFAULT;
                int32_t fd = (int32_t)SysRd32(out + 0);
                uint32_t level = SysRd32(out + 4);
                uint32_t opt = SysRd32(out + 8);
                Sock* s = GetSock(fd);
                if (!s) return -SO_EBADF;
                if (opt == 0x1009) { // SO_ERROR
                    SysWr32(out + 12, 4);
                    if (outLen >= 20) SysWr32(out + 16, (uint32_t)lastError);
                    return 0;
                }
                uint8_t val[20]{};
                int vlen = 4;
                int r = api.pGetSockOpt(s->host, MapLevel(level), MapOpt(opt), (char*)val, &vlen);
                SysWr32(out + 12, (uint32_t)(r == 0 ? vlen : 4));
                if (r == 0 && outLen >= 16) {
                    uint32_t n = std::min<uint32_t>((uint32_t)vlen, std::min<uint32_t>(20, outLen - 16));
                    std::memcpy(out + 16, val, n);
                }
                return r == 0 ? 0 : MapHostError(api.pWSAGetLastError(), false);
            }
            case 9: { // SETSOCKOPT
                int32_t fd = (int32_t)Rd(0);
                uint32_t level = Rd(4);
                uint32_t opt = Rd(8);
                uint32_t olen = Rd(12);
                Sock* s = GetSock(fd);
                if (!s) return -SO_EBADF;
                if (level == 6 && (opt == 0x2005 || opt == 0x2001)) return 0; // TCP timeout/nodelay: no-op
                uint8_t val[20]{};
                if (in && inLen > 16) std::memcpy(val, in + 16, std::min<size_t>(olen, 20));
                int r = api.pSetSockOpt(s->host, MapLevel(level), MapOpt(opt), (const char*)val, (int)std::min<uint32_t>(olen, 20));
                return r == 0 ? 0 : MapHostError(api.pWSAGetLastError(), false);
            }
            case 11: return PollIoctl(in, inLen, out, outLen);
            case 16: { // GETHOSTID
                lastError = 0;
                return (int32_t)HostIPv4U32();
            }
            case 17: return GetHostByName(in, inLen, out, outLen);
            case 20: return lastError; // GETLASTERROR
            case 21: { // INETATON
                std::string name = GuestString(in, inLen);
                uint32_t ip = 0;
                if (ParseDotted(name, ip)) { if (out && outLen >= 4) std::memcpy(out, &ip, 4); return 1; }
                auto* he = api.pGetHostByName ? api.pGetHostByName(name.c_str()) : nullptr;
                if (he && he->h_addr_list && he->h_addr_list[0]) {
                    if (out && outLen >= 4) std::memcpy(out, he->h_addr_list[0], 4);
                    return 1;
                }
                return 0;
            }
            case 22: { // INETPTON
                uint32_t ip = 0;
                if (!ParseDotted(GuestString(in, inLen), ip)) return 0;
                if (out && outLen >= 8) std::memcpy(out + 4, &ip, 4);
                return 1;
            }
            case 23: { // INETNTOP
                if (!in || inLen < 12 || !out) return 0;
                char buf[16];
                std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u", in[8], in[9], in[10], in[11]);
                uint32_t n = (uint32_t)std::strlen(buf);
                uint32_t copy = std::min(n + 1, outLen);
                std::memcpy(out, buf, copy);
                return 0;
            }
            default:
                if (out && outLen > 0) std::memset(out, 0, outLen);
                return 0;
        }
    }

    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        auto& api = WinsockApi::Get();
        if (!api.ready) return -SO_ENOBUFS;
        auto VecPtr = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        auto VecLen = [&](uint32_t i) -> uint32_t { return i < lens.size() ? lens[i] : 0; };
        switch (cmd) {
            case 12: { // RECVFROM
                if (inCount < 1 || outCount < 1) return -SO_EFAULT;
                uint8_t* par = VecPtr(0);
                int32_t fd = (int32_t)SysRd32(par);
                uint32_t flags = SysRd32(par ? par + 4 : nullptr);
                Sock* s = GetSock(fd);
                if (!s) return -SO_EBADF;
                uint8_t* data = VecPtr(inCount);
                uint32_t dlen = VecLen(inCount);
                if (!data) return -SO_EFAULT;
                if (flags & 0x02u) { // MSG_PEEK (SO_MSG_PEEK): Dolphin usa FIONREAD su Windows
                    uint32_t avail = 0;
                    api.pIoctlSocket(s->host, 0x4004667Fu, &avail);
                    lastError = 0;
                    return (int32_t)avail;
                }
                WinsockApi::SockAddrIn from{};
                int flen = (int)sizeof(from);
                bool hasAddr = outCount > 1 && VecLen(inCount + 1) > 0;
                int r = api.pRecvFrom(s->host, (char*)data, (int)dlen, (int)(flags & 0x03u),
                                      hasAddr ? (void*)&from : nullptr, hasAddr ? &flen : nullptr);
                if (r < 0 && api.pWSAGetLastError() == 10035 && !s->nonBlock && !(flags & 0x04u)) {
                    if (PollOne(s->host, 0x0100, 1000)) {
                        flen = (int)sizeof(from);
                        r = api.pRecvFrom(s->host, (char*)data, (int)dlen, (int)(flags & 0x03u),
                                          hasAddr ? (void*)&from : nullptr, hasAddr ? &flen : nullptr);
                    }
                }
                if (r >= 0) {
                    lastError = r;
                    if (hasAddr) {
                        uint8_t* ab = VecPtr(inCount + 1);
                        if (ab) WriteWiiAddr(ab, from, 8);
                    }
                    return r;
                }
                return MapHostError(api.pWSAGetLastError(), true);
            }
            case 13: { // SENDTO
                if (inCount < 2) return -SO_EFAULT;
                uint8_t* data = VecPtr(0);
                uint8_t* par = VecPtr(1);
                int32_t fd = (int32_t)SysRd32(par);
                uint32_t flags = SysRd32(par ? par + 4 : nullptr);
                uint32_t hasDest = SysRd32(par ? par + 8 : nullptr);
                Sock* s = GetSock(fd);
                if (!s) return -SO_EBADF;
                WinsockApi::SockAddrIn to{};
                const void* dest = nullptr;
                if (hasDest) { ParseWiiAddr(par + 12, to); dest = &to; }
                int r = api.pSendTo(s->host, (const char*)data, (int)VecLen(0), (int)(flags & 0x01u),
                                    dest, hasDest ? (int)sizeof(to) : 0);
                if (r < 0 && api.pWSAGetLastError() == 10035 && !s->nonBlock && !(flags & 0x04u)) {
                    if (PollOne(s->host, 0x0010, 1000))
                        r = api.pSendTo(s->host, (const char*)data, (int)VecLen(0), (int)(flags & 0x01u),
                                        dest, hasDest ? (int)sizeof(to) : 0);
                }
                if (r >= 0) { lastError = r; return r; }
                return MapHostError(api.pWSAGetLastError(), true);
            }
            case 24: return GetAddrInfo(inCount, outCount, ptrs, lens);
            case 28: return GetInterfaceOpt(inCount, outCount, ptrs, lens);
            case 27: CleanSockets(); return 0; // SO_CLEANUP
            case 26: case 29: return 0;        // STARTUP / SETINTERFACEOPT
            case 49: return IcmpPing(inCount, ptrs, lens);
            default: return 0;
        }
    }

private:
    Sock* GetSock(int32_t fd) {
        if (fd < 0 || fd >= MAX_FD || !socks[fd].valid) return nullptr;
        return &socks[fd];
    }
    int32_t AllocFd(WinsockApi::SockT host, int type) {
        for (int i = 0; i < MAX_FD; ++i) {
            if (!socks[i].valid) {
                socks[i] = {host, false, type, true};
                return i;
            }
        }
        return -SO_EMFILE;
    }
    void SetNonBlockHost(WinsockApi::SockT s) {
        auto& api = WinsockApi::Get();
        uint32_t mode = 1;
        api.pIoctlSocket(s, 0x8004667Eu, &mode);
    }
    int32_t NewSocket(int af, int type, int prot) {
        auto& api = WinsockApi::Get();
        (void)af; (void)prot;
        WinsockApi::SockT s = api.pSocket(2, type, prot);
        if (s == WinsockApi::INVALID) return MapHostError(api.pWSAGetLastError(), false);
        SetNonBlockHost(s);
        return AllocFd(s, type);
    }
    int32_t CloseSocket(int32_t fd) {
        auto& api = WinsockApi::Get();
        Sock* s = GetSock(fd);
        if (!s) return -SO_EBADF;
        int r = api.pCloseSocket(s->host);
        *s = Sock{};
        return MapRet(r, false);
    }
    int32_t ConnectSock(Sock& s, const WinsockApi::SockAddrIn& a) {
        auto& api = WinsockApi::Get();
        int r = api.pConnect(s.host, &a, (int)sizeof(a));
        if (r == 0) { lastError = 0; return 0; }
        int err = api.pWSAGetLastError();
        if (err == 10035 && !s.nonBlock) {
            if (!PollOne(s.host, 0x0010, 5000)) return -SO_ETIMEDOUT;
            int soErr = 0;
            int elen = (int)sizeof(soErr);
            if (api.pGetSockOpt(s.host, 0xFFFF, 0x1009, (char*)&soErr, &elen) != 0)
                return MapHostError(api.pWSAGetLastError(), false);
            if (soErr == 0) { lastError = 0; return 0; }
            lastError = MapHostError(soErr, false);
            return lastError;
        }
        return MapHostError(err, false);
    }
    bool PollOne(WinsockApi::SockT s, int16_t nativeEvents, int timeoutMs) {
        auto& api = WinsockApi::Get();
        WinsockApi::PollFd pfd{s, nativeEvents, 0};
        return api.pWSAPoll(&pfd, 1, timeoutMs) > 0 && pfd.revents != 0;
    }
    int32_t MapHostError(int wsaErr, bool isRw) {
        int32_t w = -1;
        switch (wsaErr) {
            case 10040: w = -SO_E2BIG; break;
            case 10038: w = -SO_EBADF; break;
            case 10048: w = -SO_EADDRINUSE; break;
            case 10054: w = -SO_ECONNRESET; break;
            case 10056: w = -SO_EISCONN; break;
            case 10057: w = -SO_ENOTCONN; break;
            case 10036: w = -SO_EINPROGRESS; break;
            case 10037: w = -SO_EALREADY; break;
            case 10013: w = -SO_EACCES; break;
            case 10061: w = -SO_ECONNREFUSED; break;
            case 10051: w = -SO_ENETUNREACH; break;
            case 10065: w = -SO_EHOSTUNREACH; break;
            case 10055: w = -SO_ENOMEM; break;
            case 10052: w = -39; break;
            case 10035: w = isRw ? -SO_EAGAIN : -SO_EINPROGRESS; break;
            case 10022: w = -SO_EINVAL; break;
            case 10014: w = -SO_EFAULT; break;
            case 10053: w = -SO_ECONNABORTED; break;
            case 10060: w = -SO_ETIMEDOUT; break;
            case 10050: w = -SO_ENETDOWN; break;
            default: w = -1; break;
        }
        lastError = w;
        return w;
    }
    int32_t MapRet(int r, bool isRw) {
        if (r >= 0) { lastError = r; return r; }
        return MapHostError(WinsockApi::Get().pWSAGetLastError(), isRw);
    }
    static int MapLevel(uint32_t level) { return level == 0xFFFFu ? 0xFFFF : (int)level; }
    static int MapOpt(uint32_t opt) {
        switch (opt) {
            case 0x0004: case 0x0080: case 0x0100: case 0x1001: case 0x1002:
            case 0x1003: case 0x1004: case 0x1008: case 0x1009:
                return (int)opt;
            default: return (int)opt;
        }
    }
    static bool ParseWiiAddr(const uint8_t* p, WinsockApi::SockAddrIn& out) {
        if (!p) return false;
        out.sin_family = p[1];
        std::memcpy(&out.sin_port, p + 2, 2);
        std::memcpy(&out.sin_addr, p + 4, 4);
        std::memset(out.sin_zero, 0, 8);
        return true;
    }
    static void WriteWiiAddr(uint8_t* p, const WinsockApi::SockAddrIn& in, uint16_t len) {
        if (!p) return;
        p[0] = (uint8_t)std::min<uint32_t>(len, 8);
        p[1] = (uint8_t)(in.sin_family & 0xFFu);
        std::memcpy(p + 2, &in.sin_port, 2);
        std::memcpy(p + 4, &in.sin_addr, 4);
    }
    static std::string GuestString(const uint8_t* p, uint32_t len) {
        if (!p) return "";
        uint32_t n = 0;
        while (n < len && p[n] != 0) ++n;
        return std::string((const char*)p, n);
    }
    static bool ParseDotted(const std::string& s, uint32_t& ipNetOrderVal) {
        uint8_t oct[4]{};
        int part = 0;
        uint32_t cur = 0;
        bool anyDigit = false;
        for (char c : s) {
            if (c >= '0' && c <= '9') {
                cur = cur * 10 + (uint32_t)(c - '0');
                if (cur > 255) return false;
                anyDigit = true;
            } else if (c == '.') {
                if (!anyDigit || part >= 3) return false;
                oct[part++] = (uint8_t)cur;
                cur = 0;
                anyDigit = false;
            } else return false;
        }
        if (!anyDigit || part != 3) return false;
        oct[3] = (uint8_t)cur;
        std::memcpy(&ipNetOrderVal, oct, 4);
        return true;
    }
    static uint32_t HostIPv4U32() {
        static uint32_t cached = (10u << 24) | (1u << 16) | (1u << 8) | 30u;
        static bool tried = false;
        if (tried) return cached;
        tried = true;
        auto& api = WinsockApi::Get();
        if (!api.ready) return cached;
        WinsockApi::SockT s = api.pSocket(2, 2, 0);
        if (s == WinsockApi::INVALID) return cached;
        WinsockApi::SockAddrIn a{};
        a.sin_family = 2;
        a.sin_port = 0x3500; // 53 in network order
        uint8_t ipb[4] = {8, 8, 8, 8};
        std::memcpy(&a.sin_addr, ipb, 4);
        if (api.pConnect(s, &a, (int)sizeof(a)) == 0 || api.pWSAGetLastError() == 10035) {
            WinsockApi::SockAddrIn me{};
            int ml = (int)sizeof(me);
            if (api.pGetSockName(s, &me, &ml) == 0) {
                uint8_t mb[4];
                std::memcpy(mb, &me.sin_addr, 4);
                cached = ((uint32_t)mb[0] << 24) | ((uint32_t)mb[1] << 16) | ((uint32_t)mb[2] << 8) | mb[3];
            }
        }
        api.pCloseSocket(s);
        return cached;
    }
    static int32_t ConvertEvents(int32_t events, bool toNative) {
        static const struct { int native; int32_t wii; } map[] = {
            {0x0100, 0x0001}, {0x0200, 0x0002}, {0x0400, 0x0004}, {0x0010, 0x0008},
            {0x0020, 0x0010}, {0x0001, 0x0020}, {0x0002, 0x0040}, {0x0004, 0x0080},
        };
        int32_t out = 0;
        for (auto& m : map) {
            if (toNative) { if (events & m.wii) out |= m.native; }
            else { if (events & m.native) out |= m.wii; }
        }
        return out;
    }
    int32_t PollIoctl(const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) {
        auto& api = WinsockApi::Get();
        if (!in || inLen < 8 || !out) return -SO_EINVAL;
        int64_t timeout = SysRd64(in);
        uint32_t nfds = outLen / 12;
        if (nfds == 0 || nfds > MAX_FD) return -SO_EINVAL;
        WinsockApi::PollFd pfds[MAX_FD]{};
        int32_t hostIdx[MAX_FD];
        for (uint32_t i = 0; i < MAX_FD; ++i) hostIdx[i] = -1;
        uint32_t nHost = 0;
        for (uint32_t i = 0; i < nfds; ++i) {
            uint8_t* e = out + i * 12;
            int32_t fd = (int32_t)SysRd32(e);
            int32_t ev = (int32_t)SysRd16(e + 4);
            Sock* s = GetSock(fd);
            if (!s) { SysWr16(e + 6, 0x0080); continue; }
            pfds[nHost] = {s->host, (int16_t)ConvertEvents(ev, true), 0};
            hostIdx[i] = (int32_t)nHost;
            ++nHost;
        }
        int waitMs = (timeout < 0) ? 100 : (int)std::min<int64_t>(timeout, 1000);
        int r = (nHost > 0) ? api.pWSAPoll(pfds, nHost, waitMs) : 0;
        int32_t ready = 0;
        for (uint32_t i = 0; i < nfds; ++i) {
            if (hostIdx[i] < 0) continue;
            int32_t rev = ConvertEvents(pfds[hostIdx[i]].revents, false);
            SysWr16(out + i * 12 + 6, (uint16_t)rev);
            if (rev) ++ready;
        }
        lastError = (r < 0) ? MapHostError(api.pWSAGetLastError(), false) : ready;
        return (r < 0) ? lastError : ready;
    }
    int32_t GetHostByName(const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) {
        auto& api = WinsockApi::Get();
        if (!api.pGetHostByName || outLen != 0x460 || !out) return -1;
        std::string name = GuestString(in, inLen);
        auto* he = api.pGetHostByName(name.c_str());
        if (!he || !he->h_name) return -1;
        const uint32_t guest = ioctlOutGuestAddr;
        uint32_t nameLen = (uint32_t)std::strlen(he->h_name) + 1;
        if (nameLen > 0x110 - 0x10) return -1;
        std::memset(out, 0, outLen);
        std::memcpy(out + 0x10, he->h_name, nameLen);
        SysWr32(out + 0, guest + 0x10);
        int num = 0;
        if (he->h_addr_list)
            while (he->h_addr_list[num] && num < 71) {
                std::memcpy(out + 0x110 + num * 4, he->h_addr_list[num], 4);
                ++num;
            }
        for (int i = 0; i < num; ++i) SysWr32(out + 0x340 + i * 4, guest + 0x110 + i * 4);
        SysWr32(out + 0x340 + num * 4, guest + 4); // aliases: come Dolphin
        SysWr32(out + 12, guest + 0x340);
        SysWr16(out + 8, 2);
        SysWr16(out + 10, 4);
        lastError = 0;
        return 0;
    }
    int32_t GetAddrInfo(uint32_t inCount, uint32_t outCount, const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) {
        auto& api = WinsockApi::Get();
        if (!api.pGetAddrInfo || outCount < 1) return -305;
        auto VecPtr = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        auto VecLen = [&](uint32_t i) -> uint32_t { return i < lens.size() ? lens[i] : 0; };
        WinsockApi::AddrInfo hints{};
        const WinsockApi::AddrInfo* hp = nullptr;
        if (inCount > 2 && VecPtr(2) && VecLen(2) >= 20) {
            uint8_t* h = VecPtr(2);
            hints.ai_flags = (int32_t)SysRd32(h + 0);
            hints.ai_family = (int32_t)SysRd32(h + 4);
            hints.ai_socktype = (int32_t)SysRd32(h + 8);
            hints.ai_protocol = (int32_t)SysRd32(h + 12);
            hints.ai_addrlen = SysRd32(h + 16);
            hp = &hints;
        }
        std::string node, service;
        const char* nodeP = nullptr;
        const char* svcP = nullptr;
        if (inCount > 0 && VecPtr(0) && VecLen(0) > 0) { node = GuestString(VecPtr(0), VecLen(0)); nodeP = node.c_str(); }
        if (inCount > 1 && VecPtr(1) && VecLen(1) > 0) { service = GuestString(VecPtr(1), VecLen(1)); svcP = service.c_str(); }
        WinsockApi::AddrInfo* res = nullptr;
        if (api.pGetAddrInfo(nodeP, svcP, hp, &res) != 0) return -305;
        uint8_t* out = VecPtr(inCount);
        uint32_t outLen = VecLen(inCount);
        const uint32_t guest = (inCount < ioctlvGuestAddrs.size()) ? ioctlvGuestAddrs[inCount] : 0;
        uint32_t addrGuest = guest + 0x460;
        uint32_t entryOff = 0;
        for (auto* it = res; it; it = it->ai_next) {
            if (entryOff + 0x20 > outLen) break;
            uint8_t* e = out + entryOff;
            SysWr32(e + 0x00, (uint32_t)it->ai_flags);
            SysWr32(e + 0x04, (uint32_t)it->ai_family);
            SysWr32(e + 0x08, (uint32_t)it->ai_socktype);
            SysWr32(e + 0x0C, (uint32_t)it->ai_protocol);
            SysWr32(e + 0x10, (uint32_t)it->ai_addrlen);
            SysWr32(e + 0x14, 0);
            if (it->ai_addr) {
                SysWr32(e + 0x18, addrGuest);
                if (addrGuest - guest + 0x1C <= outLen) {
                    uint8_t* sp = out + (addrGuest - guest);
                    sp[0] = (uint8_t)(it->ai_addrlen & 0xFFu);
                    sp[1] = (uint8_t)(it->ai_addr->sin_family & 0xFFu);
                    std::memcpy(sp + 2, (const uint8_t*)it->ai_addr + 2, 14);
                }
                addrGuest += 0x1C;
            } else {
                SysWr32(e + 0x18, 0);
            }
            SysWr32(e + 0x1C, it->ai_next ? guest + entryOff + 0x20 : 0);
            entryOff += 0x20;
        }
        api.pFreeAddrInfo(res);
        lastError = 0;
        return 0;
    }
    int32_t GetInterfaceOpt(uint32_t inCount, uint32_t outCount, const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) {
        if (inCount < 1 || outCount < 1 || ptrs.size() < inCount + outCount) return -51;
        auto VecPtr = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        uint8_t* in0 = VecPtr(0);
        uint32_t param = SysRd32(in0);
        uint32_t param2 = SysRd32(in0 ? in0 + 4 : nullptr);
        if (param != 0xFFFEu) return -51;
        uint8_t* out0 = VecPtr(inCount);
        uint8_t* out1 = (outCount > 1) ? VecPtr(inCount + 1) : nullptr;
        auto W0 = [&](uint32_t v) { if (out0) SysWr32(out0, v); };
        switch (param2) {
            case 0xB003: { // DNS primario/secondario (fallback pubblici; host DNS non interrogato)
                W0((8u << 24) | (8u << 16) | (8u << 8) | 8u);
                if (out0 && lens[inCount] >= 8) SysWr32(out0 + 4, (8u << 24) | (8u << 16) | (4u << 8) | 4u);
                break;
            }
            case 0x1003: W0(0); break; // errore interfaccia
            case 0x1004: { // MAC address (sintetico locale)
                static const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
                if (out0) std::memcpy(out0, mac, 6);
                break;
            }
            case 0x1005: W0(1); break;      // link state
            case 0x3001: W0(0x10); break;
            case 0x4002: W0(1); break;      // numero tabelle IP
            case 0x4003: { // tabella IP: indirizzo, maschera, broadcast
                if (out1) SysWr32(out1, 0xC);
                const uint32_t ip = HostIPv4U32();
                W0(ip);
                if (out0 && lens[inCount] >= 12) {
                    SysWr32(out0 + 4, (255u << 24) | (255u << 16) | (255u << 8));
                    SysWr32(out0 + 8, (ip & 0xFFFFFF00u) | 0xFFu);
                }
                break;
            }
            case 0x4005: W0(0x20); break;   // dimensione routing table header
            case 0x4006: { // routing table: una voce default
                uint32_t off = 0;
                if (out0 && lens[inCount] >= 8) off = SysRd32(out0 + 4);
                const uint32_t lim = (outCount > 1) ? SysRd32(VecPtr(inCount + 1)) : 0;
                (void)lim;
                if (out0) {
                    if (off + 24 <= lens[inCount]) {
                        SysWr32(out0 + off + 0, 0);
                        SysWr32(out0 + off + 4, (255u << 24) | (255u << 16) | (255u << 8));
                        SysWr32(out0 + off + 8, (10u << 24) | (1u << 8) | 1u);
                        SysWr32(out0 + off + 12, 1);
                        SysWr32(out0 + off + 16, 0);
                        SysWr32(out0 + off + 20, 0);
                    }
                    if (out1) SysWr32(out1, 24);
                }
                break;
            }
            case 0x6003: case 0x600A: case 0x600C: W0(0x80); break;
            case 0xB002: W0(2); break;
            default: break;
        }
        return 0;
    }
    int32_t IcmpPing(uint32_t inCount, const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) {
        auto& api = WinsockApi::Get();
        if (inCount < 1 || ptrs.empty() || !ptrs[0]) return -1;
        uint8_t* par = ptrs[0];
        int32_t fd = (int32_t)SysRd32(par);
        Sock* s = GetSock(fd);
        if (!s) return -1;
        uint64_t timeoutMs = (uint64_t)SysRd64(par + 8);
        if (timeoutMs > 5000) timeoutMs = 5000;
        uint8_t pkt[32]{};
        pkt[0] = 8; pkt[1] = 0;
        uint16_t id = SysRd16(par + 18);
        pkt[4] = (uint8_t)(id >> 8); pkt[5] = (uint8_t)id;
        if (inCount > 1 && lens.size() > 1 && ptrs.size() > 1 && ptrs[1] && lens[1] == sizeof(pkt))
            std::memcpy(pkt, ptrs[1], sizeof(pkt));
        uint16_t sum = 0;
        for (int i = 0; i < 32; i += 2) sum += (uint16_t)(((uint16_t)pkt[i] << 8) | pkt[i + 1]);
        while (sum >> 16) sum = (uint16_t)((sum & 0xFFFF) + (sum >> 16));
        uint16_t cks = (uint16_t)~sum;
        pkt[2] = (uint8_t)(cks >> 8); pkt[3] = (uint8_t)cks;
        WinsockApi::SockAddrIn to{};
        to.sin_family = 2;
        if (lens[0] >= 24) std::memcpy(&to.sin_addr, par + 20, 4);
        if (api.pSendTo(s->host, (const char*)pkt, (int)sizeof(pkt), 0, &to, (int)sizeof(to)) <= 0) return 0;
        if (!PollOne(s->host, 0x0100, (int)timeoutMs)) return 0;
        uint8_t reply[64];
        WinsockApi::SockAddrIn from{};
        int flen = (int)sizeof(from);
        api.pRecvFrom(s->host, (char*)reply, (int)sizeof(reply), 0, &from, &flen);
        return 0;
    }
};

// =============================================================================
// /dev/net/kd/request: inizializzazione socket KD (WiiConnect24). Solo le
// ioctl di startup/lockup sono necessarie ai giochi/rete; mail e download
// WC24 non sono implementati (errori espliciti).
// =============================================================================
class DeviceNetKd : public IOSDevice {
public:
    DeviceNetIPTop* netTop = nullptr;
    int wc24Stage = 0; // 0 nessuno, 1 ID generato, 2 registrato (sintetico, come il path default-ID di Dolphin)

    int32_t Open(const std::string&, uint32_t) override { return 0; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return -1; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return -1; }

    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        (void)in; (void)inLen;
        auto Wr32 = [&](uint32_t v, size_t off) { if (out && outLen >= off + 4) SysWr32(out + off, v); };
        switch (cmd) {
            case 0x01: case 0x02: case 0x03: Wr32(0, 0); return 0; // suspend/resume scheduler
            case 0x04: // KD_GET_TIME_TRIGGERS
                if (!out || outLen < 12) return -4;
                Wr32(0, 0); Wr32(0, 4); Wr32(0, 8);
                return 0;
            case 0x05: return 0; // SET_SCHEDULE_SPAN
            case 0x06: Wr32(0, 0); Wr32(0, 4); return 0; // STARTUP_SOCKET
            case 0x07: if (netTop) netTop->CleanSockets(); return 0; // CLEANUP_SOCKET
            case 0x08: case 0x09: return 0; // LOCK/UNLOCK_SOCKET
            case 0x0A: Wr32((uint32_t)-14, 0); return 0; // CHECK_MAIL_NOW: nessun handle mailbox -> WC24_ERR_BROKEN
            case 0x0B: Wr32((uint32_t)-32, 0); return 0; // SEND_MAIL_NOW: POST ai server WC24 (spenti) -> WC24_ERR_SERVER
            case 0x0C: return 0; // RECEIVE_MAIL_NOW: nessun case in Dolphin (SUCCESS senza write)
            case 0x0E: Wr32((uint32_t)-14, 0); return 0; // DOWNLOAD_NOW_EX: nessuna DL list -> WC24_ERR_BROKEN
            case 0x0D: return 0; // SAVE_MAIL_NOW (NI in Dolphin)
            case 0x0F: { // REQUEST_GENERATED_USER_ID (Output: 32 byte)
                int32_t ret = 0;
                if (wc24Stage == 2) ret = -36;      // WC24_ERR_ID_REGISTERED
                else if (wc24Stage == 1) ret = -35; // WC24_ERR_ID_GENERATED
                else wc24Stage = 1;
                Wr32((uint32_t)ret, 0);
                if (out && outLen >= 12) {
                    uint64_t uid = 0x0000000100000001ull; // sintetico, nessun NWC24 config persistente
                    uint32_t b[2] = {(uint32_t)(uid >> 32), (uint32_t)uid};
                    SysWr32(out + 4, b[0]);
                    SysWr32(out + 8, b[1]);
                }
                Wr32((uint32_t)wc24Stage, 12);
                return 0;
            }
            case 0x10: { // REGISTER_USER_ID: path default-ID (OK offline), poi ID_REGISTERED
                Wr32(0, 4);
                if (wc24Stage == 2) { Wr32((uint32_t)-36, 0); return 0; }
                wc24Stage = 2;
                Wr32(0, 0);
                return 0;
            }
            case 0x1E: // GET_SCHEDULER_STAT
                if (!out || outLen < 16) return -4;
                std::memset(out, 0, std::min<uint32_t>(outLen, 256));
                return 0;
            case 0x1F: case 0x20: case 0x21: case 0x22: return 0;
            case 0x28: // REQUEST_SHUTDOWN
                if (!in || inLen < 8 || !out || outLen < 4) return -4;
                if (netTop) netTop->CleanSockets();
                return 0;
            default:
                if (out && outLen > 0) std::memset(out, 0, outLen);
                return 0;
        }
    }

    int32_t IOCtlV(int32_t, uint32_t, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        for (uint32_t i = inCount; i < inCount + outCount && i < ptrs.size() && i < lens.size(); ++i)
            if (ptrs[i] && lens[i] > 0) std::memset(ptrs[i], 0, lens[i]);
        return 0;
    }
};

// =============================================================================
// Tastiera HID USB virtuale condivisa dai device /dev/usb/oh0, /dev/usb/hid
// (HIDv5) e /dev/usb/ven (nessun device vendor: enumerazione vuota, come un
// sistema con solo una tastiera collegata). Descrittori in formato wire
// little-endian; le varianti per GETDEVPARAMS hanno i campi a 16 bit BE.
// =============================================================================
struct VirtualUsbKeyboard {
    static constexpr uint16_t VID = 0x057E;
    static constexpr uint16_t PID = 0x0337;
    static constexpr uint8_t DEVICE_DESC[18] = {
        0x12, 0x01, 0x10, 0x01, 0x00, 0x00, 0x00, 0x08,
        0x7E, 0x05, 0x37, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01};
    static constexpr uint8_t CONFIG_DESC[41] = {
        0x09, 0x02, 0x29, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32,             // config
        0x09, 0x21, 0x10, 0x01, 0x00, 0x01, 0x22, 0x2B, 0x00,             // HID
        0x09, 0x04, 0x00, 0x00, 0x02, 0x03, 0x01, 0x01, 0x00,             // interface
        0x07, 0x05, 0x81, 0x03, 0x08, 0x00, 0x0A,                         // endpoint IN
        0x07, 0x05, 0x01, 0x03, 0x08, 0x00, 0x0A};                        // endpoint OUT
    static constexpr uint8_t HID_DESC[9] = {0x09, 0x21, 0x10, 0x01, 0x00, 0x01, 0x22, 0x2B, 0x00};
    static constexpr uint8_t REPORT_DESC[63] = {
        0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
        0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
        0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
        0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};

    static void CopyBeDesc(uint8_t* dst, const uint8_t* src, size_t len, std::initializer_list<size_t> be16Offsets) {
        std::memcpy(dst, src, len);
        for (size_t off : be16Offsets) std::swap(dst[off], dst[off + 1]);
    }

    // Restituisce i byte trasferiti (>= 0) o -4 (IPC_EINVAL/stall) su richiesta non supportata.
    static int32_t HandleControl(uint8_t reqType, uint8_t request, uint16_t value, uint16_t index,
                                 uint8_t* data, uint32_t cap) {
        const uint8_t dir = (uint8_t)((reqType >> 7) & 1u);
        const uint8_t type = (uint8_t)((reqType >> 5) & 3u);
        if (type == 0) { // standard
            if (request == 6) { // GET_DESCRIPTOR
                const uint8_t* src = nullptr;
                size_t slen = 0;
                switch (value >> 8) {
                    case 1: src = DEVICE_DESC; slen = sizeof(DEVICE_DESC); break;
                    case 2: src = CONFIG_DESC; slen = sizeof(CONFIG_DESC); break;
                    case 0x21: src = HID_DESC; slen = sizeof(HID_DESC); break;
                    case 0x22: src = REPORT_DESC; slen = sizeof(REPORT_DESC); break;
                    default: return -4;
                }
                uint32_t n = (uint32_t)std::min<size_t>(slen, cap);
                if (data && n) std::memcpy(data, src, n);
                return (int32_t)n;
            }
            if (request == 9) return 0;  // SET_CONFIGURATION
            if (request == 11) return (value & 0xFFu) == 0 ? 0 : -4; // SET_INTERFACE (solo alt 0)
            if (request == 10) {         // GET_INTERFACE
                if (data && cap >= 1) data[0] = 0;
                return 1;
            }
            if (request == 0) { // GET_STATUS
                if (data && cap >= 2) { data[0] = 0; data[1] = 0; }
                return 2;
            }
            if (request == 1 || request == 5) return 0; // CLEAR_FEATURE / SET_FEATURE
            return -4;
        }
        if (type == 1) { // class (HID)
            if (dir == 0) return 0; // SET_PROTOCOL / SET_IDLE / SET_REPORT: accetta e scarta
            if (request == 0x0A) { if (data && cap >= 1) data[0] = 0; return 1; } // GET_IDLE
            if (request == 0x0B) { if (data && cap >= 1) data[0] = 1; return 1; } // GET_PROTOCOL (boot)
            (void)index;
            return -4;
        }
        return -4;
    }
};

// =============================================================================
// /dev/usb/oh0 (USBv0): root hub con una tastiera HID virtuale.
// Root: GETRHDESCA, GETDEVLIST, RH port status, insertion hook (risposta
// immediata se il device e' presente). Device fd (/dev/usb/oh0/vvvv/pppp):
// CTRLMSG/INTRMSG per la tastiera; BLK/ISO non supportati (-4).
// =============================================================================
class DeviceUsbOh0 : public IOSDevice {
public:
    std::function<std::array<uint8_t, 8>()> pollKeyboard;
    std::map<int32_t, uint64_t> fdVidPid; // fd -> (vid<<16|pid), 0 = root hub

    void BindHandle(int32_t fd, const std::string& path) override {
        uint64_t id = 0;
        if (path.rfind("/dev/usb/oh0/", 0) == 0) {
            unsigned v = 0, p = 0;
            if (std::sscanf(path.c_str() + 13, "%x/%x", &v, &p) == 2) id = ((uint64_t)v << 16) | p;
        }
        fdVidPid[fd] = id;
    }

    int32_t Open(const std::string& path, uint32_t) override {
        if (path == "/dev/usb/oh0") return 0;
        if (path.rfind("/dev/usb/oh0/", 0) == 0) {
            unsigned v = 0, p = 0;
            if (std::sscanf(path.c_str() + 13, "%x/%x", &v, &p) == 2 &&
                v == VirtualUsbKeyboard::VID && p == VirtualUsbKeyboard::PID)
                return 0;
        }
        return -2; // IPC_ENOENT
    }
    int32_t Close(int32_t fd) override { fdVidPid.erase(fd); return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return -1; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return -1; }

    int32_t IOCtl(int32_t fd, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        const uint64_t id = VidPidOf(fd);
        if (id == 0) {
            if (cmd == 15) { // GETRHDESCA
                if (!out || outLen != 4) return -4;
                SysWr32(out, 0x02000302u);
                return 0;
            }
            if (cmd == 31) { // CANCEL_INSERT_HOOK
                if (!in || inLen != 4) return -4;
                return 0;
            }
            return -4;
        }
        if (cmd == 26 || cmd == 5 || cmd == 6 || cmd == 29) return 0; // removal hook (immediato), suspend/resume/reset
        return -4;
    }

    int32_t IOCtlV(int32_t fd, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        auto VecPtr = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        auto VecLen = [&](uint32_t i) -> uint32_t { return i < lens.size() ? lens[i] : 0; };
        const uint64_t id = VidPidOf(fd);
        if (id == 0) {
            switch (cmd) {
                case 12: { // GETDEVLIST
                    if (inCount < 2 || outCount < 2) return -4;
                    uint8_t* maxP = VecPtr(0);
                    uint8_t* clsP = VecPtr(1);
                    uint8_t* cntP = VecPtr(inCount);
                    uint8_t* entP = VecPtr(inCount + 1);
                    if (!maxP || !clsP || !cntP || !entP) return -4;
                    const uint8_t maxEntries = *maxP;
                    const uint8_t ifaceClass = *clsP;
                    if (VecLen(inCount + 1) != (uint32_t)maxEntries * 8u) return -4;
                    uint8_t count = 0;
                    if ((ifaceClass == 0 || ifaceClass == 3) && maxEntries > 0) {
                        SysWr32(entP + 0, 0);
                        SysWr16(entP + 4, VirtualUsbKeyboard::VID);
                        SysWr16(entP + 6, VirtualUsbKeyboard::PID);
                        count = 1;
                    }
                    *cntP = count;
                    return 0;
                }
                case 20: { // GETRHPORTSTATUS
                    if (outCount < 1) return -4;
                    uint8_t* o = VecPtr(inCount);
                    if (o && VecLen(inCount) >= 1) o[0] = 0x01; // port connected
                    if (o && VecLen(inCount) >= 2) o[1] = 0x00;
                    return 0;
                }
                case 25: return 0; // SETRHPORTSTATUS
                case 27: {         // DEVINSERTHOOK
                    if (inCount < 2) return -4;
                    uint16_t vid = SysRd16(VecPtr(0));
                    uint16_t pid = SysRd16(VecPtr(1));
                    return (vid == VirtualUsbKeyboard::VID && pid == VirtualUsbKeyboard::PID) ? 0 : -2;
                }
                case 30: { // DEVINSERTHOOKID
                    if (inCount < 3 || outCount < 1) return -4;
                    uint16_t vid = SysRd16(VecPtr(0));
                    uint16_t pid = SysRd16(VecPtr(1));
                    SysWr32(VecPtr(inCount), ((uint32_t)vid << 16) | pid);
                    return (vid == VirtualUsbKeyboard::VID && pid == VirtualUsbKeyboard::PID) ? 0 : -2;
                }
                case 28: return 0; // DEVICECLASSCHANGE (device unico: nessun cambio)
                default: return -4;
            }
        }
        // Device fd: tastiera HID
        switch (cmd) {
            case 0: { // CTRLMSG (v0: 5 vettori in, 1 out)
                if (inCount < 5 || outCount < 1) return -4;
                uint8_t reqType = VecPtr(0) ? VecPtr(0)[0] : 0;
                uint8_t request = VecPtr(1) ? VecPtr(1)[0] : 0;
                uint16_t value = SysRd16(VecPtr(2));
                uint16_t index = SysRd16(VecPtr(3));
                (void)SysRd16(VecPtr(4)); // length dichiarata: prevale la dimensione del vettore out
                return VirtualUsbKeyboard::HandleControl(reqType, request, value, index,
                                                         VecPtr(inCount), VecLen(inCount));
            }
            case 2: { // INTRMSG
                if (inCount < 2 || outCount < 1) return -4;
                uint8_t endpoint = VecPtr(0) ? VecPtr(0)[0] : 0;
                uint16_t length = SysRd16(VecPtr(1));
                uint8_t* data = VecPtr(inCount);
                uint32_t cap = VecLen(inCount);
                if (endpoint == 0x81) {
                    auto rep = KeyboardReport();
                    uint32_t n = std::min<uint32_t>(std::min<uint32_t>(length, 8), cap);
                    if (data && n) std::memcpy(data, rep.data(), n);
                    return (int32_t)n;
                }
                if (endpoint == 0x01) return (int32_t)std::min<uint32_t>(length, cap); // OUT: scarta
                return -4;
            }
            default: return -4; // BLK/LBLK/ISO non presenti sulla tastiera
        }
    }

private:
    uint64_t VidPidOf(int32_t fd) const {
        auto it = fdVidPid.find(fd);
        return it == fdVidPid.end() ? 0 : it->second;
    }
    std::array<uint8_t, 8> KeyboardReport() const {
        if (pollKeyboard) return pollKeyboard();
        return {};
    }
};

// =============================================================================
// Traduzione di un puntatore guest (MEM1/MEM2) in puntatore host.
inline uint8_t* TranslatePtr(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, uint32_t addr, size_t len = 1) {
    if (addr == 0) return nullptr;
    uint8_t top1 = (addr >> 24) & 0xF8;
    if (top1 == 0x00 || top1 == 0x80 || top1 == 0xC0 || top1 == 0xE0) {
        uint32_t off = addr & (uint32_t)(m1Sz - 1);
        return (mem1 && off + len <= m1Sz) ? (mem1 + off) : nullptr;
    }
    uint8_t top2 = (addr >> 24) & 0xFC;
    if (top2 == 0x10 || top2 == 0x90 || top2 == 0xD0) {
        uint32_t off = addr & (uint32_t)(m2Sz - 1);
        return (mem2 && off + len <= m2Sz) ? (mem2 + off) : nullptr;
    }
    return nullptr;
}

// Base comune USBv5 (/dev/usb/hid e /dev/usb/ven dal resource manager).
// =============================================================================
class DeviceUsbV5Base : public IOSDevice {
public:
    std::function<std::array<uint8_t, 8>()> pollKeyboard;
    // GETDEVICECHANGE (ioctl 1) e' asincrono, come in Dolphin
    // (USBV5ResourceManager::GetDeviceChange): risponde subito solo se ci sono
    // cambi pendenti (all'avvio i device presenti), altrimenti la richiesta resta
    // in attesa di un cambio device. Senza questo, libogc riarma subito
    // GETDEVICECHANGE dopo ATTACHFINISH e il ping-pong esaurisce l'heap IPC.
    bool hasPendingDeviceChanges = true;
    bool deviceChangeHookActive = false;
    uint32_t deviceChangeHookReq = 0;

    bool HasDeviceChangeHook() const { return deviceChangeHookActive; }
    void ArmDeviceChangeHook(uint32_t reqAddr) {
        deviceChangeHookActive = true;
        deviceChangeHookReq = reqAddr;
    }
    int32_t FillDeviceChange(uint8_t* out, uint32_t outLen) {
        if (!out || outLen != 0x180) return -4;
        std::memset(out, 0, outLen);
        if (!HasKeyboard()) return 0;
        out[0] = 0; // reserved = interface number (HID) / 0xE7 (VEN, qui assente)
        out[1] = 0; // index
        SysWr16(out + 2, 0x21);
        SysWr16(out + 4, VirtualUsbKeyboard::VID);
        SysWr16(out + 6, VirtualUsbKeyboard::PID);
        SysWr16(out + 8, 0x21);
        out[10] = 0; // interface number
        out[11] = 1; // num altsettings
        return 1;
    }
    uint32_t CompleteDeviceChangeHook(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, int32_t result) {
        if (!deviceChangeHookActive) return 0;
        uint32_t reqAddr = deviceChangeHookReq;
        deviceChangeHookActive = false;
        deviceChangeHookReq = 0;
        if (IPCRequest* req = reinterpret_cast<IPCRequest*>(
                TranslatePtr(mem1, m1Sz, mem2, m2Sz, reqAddr, sizeof(IPCRequest)))) {
            req->ret = (int32_t)WII_BYTESWAP32((uint32_t)result);
        }
        return reqAddr;
    }

    int32_t Open(const std::string&, uint32_t) override { return 0; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return -1; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return -1; }

protected:
    virtual bool HasKeyboard() const = 0;
    virtual bool IsHid() const = 0;

    std::array<uint8_t, 8> KeyboardReport() const {
        if (pollKeyboard) return pollKeyboard();
        return {};
    }
    static bool ValidDeviceId(const uint8_t* p) {
        return p && p[1] == 0 && SysRd16(p + 2) == 0x21;
    }
    int32_t RootIOCtl(uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) {
        switch (cmd) {
            case 0: { // GETVERSION
                if (inLen != 0 || !out || outLen != 0x20) return -4;
                SysWr32(out, 0x50001u);
                return 0;
            }
            case 1: // GETDEVICECHANGE (la parte asincrona e' gestita in ProcessRequest)
                return FillDeviceChange(out, outLen);
            case 2: // SHUTDOWN
                return (inLen == 0 && outLen == 0) ? 0 : -4;
            case 6: return 0; // ATTACHFINISH
            case 3: case 7: case 16: case 17: { // device ioctls
                if (!in || inLen != 0x20 || !HasKeyboard() || !ValidDeviceId(in)) return -4;
                if (cmd == 3) return GetDeviceParams(in, out, outLen);
                if (cmd == 7) return in[8] == 0 ? 0 : -4; // SETALTERNATE (alt a offset 8)
                return 0; // SUSPEND_RESUME / CANCELENDPOINT
            }
            default:
                if (out && outLen > 0) std::memset(out, 0, outLen);
                return 0; // default Dolphin: SUCCESS per HIDv5 e VEN
        }
    }
    int32_t GetDeviceParams(const uint8_t* in, uint8_t* out, uint32_t outLen) {
        if (!out || (IsHid() ? outLen != 0x60 : outLen != 0xC0)) return -4;
        if (in[8] != 0) return -4; // alt_setting deve esistere (solo alt 0)
        std::memset(out, 0, outLen);
        SysWr32(out + 0, SysRd32(in + 0));
        SysWr32(out + 4, 1);
        if (IsHid()) {
            CopyBeDesc(out + 36, VirtualUsbKeyboard::DEVICE_DESC, 18, {2, 8, 10, 12});
            CopyBeDesc(out + 56, VirtualUsbKeyboard::CONFIG_DESC, 9, {2});
            std::memcpy(out + 68, VirtualUsbKeyboard::CONFIG_DESC + 18, 9); // interface: nessun u16
            CopyBeDesc(out + 80, VirtualUsbKeyboard::CONFIG_DESC + 27, 7, {4}); // endpoint IN
            CopyBeDesc(out + 88, VirtualUsbKeyboard::CONFIG_DESC + 34, 7, {4}); // endpoint OUT
        } else {
            CopyBeDesc(out + 20, VirtualUsbKeyboard::DEVICE_DESC, 18, {2, 8, 10, 12});
            CopyBeDesc(out + 40, VirtualUsbKeyboard::CONFIG_DESC, 9, {2});
            std::memcpy(out + 52, VirtualUsbKeyboard::CONFIG_DESC + 18, 9);
            CopyBeDesc(out + 64, VirtualUsbKeyboard::CONFIG_DESC + 27, 7, {4});
            CopyBeDesc(out + 72, VirtualUsbKeyboard::CONFIG_DESC + 34, 7, {4});
        }
        return 0;
    }
    static void CopyBeDesc(uint8_t* dst, const uint8_t* src, size_t len, std::initializer_list<size_t> offs) {
        VirtualUsbKeyboard::CopyBeDesc(dst, src, len, offs);
    }
};

// /dev/usb/hid (HIDv5): la tastiera virtuale e' l'unico device HID.
class DeviceUsbHid : public DeviceUsbV5Base {
public:
    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        return RootIOCtl(cmd, in, inLen, out, outLen);
    }
    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        auto VecPtr = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        if (cmd != 18 && cmd != 19) return -4;
        if (inCount + outCount != 2) return -4;
        uint8_t* par = VecPtr(0);
        if (!HasKeyboard() || !ValidDeviceId(par)) return -4;
        uint8_t* data = VecPtr(inCount);
        uint32_t cap = inCount < lens.size() ? lens[inCount] : 0;
        if (cmd == 18) { // CTRLMSG (v5: param@8..., data = vettore out)
            return VirtualUsbKeyboard::HandleControl(par[8], par[9], SysRd16(par + 10), SysRd16(par + 12), data, cap);
        }
        // INTRMSG: campo a +8 != 0 -> endpoint OUT, altrimenti IN (come HIDv5 Dolphin)
        if (SysRd32(par + 8) != 0) return (int32_t)cap;
        auto rep = KeyboardReport();
        uint32_t n = std::min<uint32_t>(8, cap);
        if (data && n) std::memcpy(data, rep.data(), n);
        return (int32_t)n;
    }

protected:
    bool HasKeyboard() const override { return true; }
    bool IsHid() const override { return true; }
};

// /dev/usb/ven (VEN): nessun device vendor collegato in questo sistema.
class DeviceUsbVen : public DeviceUsbV5Base {
public:
    int32_t IOCtl(int32_t, uint32_t cmd, const uint8_t* in, uint32_t inLen, uint8_t* out, uint32_t outLen) override {
        return RootIOCtl(cmd, in, inLen, out, outLen);
    }
    int32_t IOCtlV(int32_t, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>&, const std::vector<uint32_t>&) override {
        (void)cmd; (void)inCount; (void)outCount;
        return -4; // nessun device: lookup fallisce sempre (come Dolphin senza device)
    }

protected:
    bool HasKeyboard() const override { return false; }
    bool IsHid() const override { return false; }
};

// =============================================================================
// /dev/net/ncd/manage: configurazione di rete Wii (config.dat in NAND).
// =============================================================================
class DeviceNetNcd : public IOSDevice {
public:
#pragma pack(push, 1)
    struct ProxySettings {
        uint8_t useProxy = 0;
        uint8_t useProxyUserAndPass = 0;
        uint8_t padding1[2]{};
        uint8_t proxyName[255]{};
        uint8_t padding2 = 0;
        uint16_t proxyPort = 0;
        uint8_t proxyUsername[32]{};
        uint8_t padding3 = 0;
        uint8_t proxyPassword[32]{};
    };
    struct ConnectionSettings {
        uint8_t flags = 0;
        uint8_t padding1[3]{};
        uint8_t ip[4]{};
        uint8_t netmask[4]{};
        uint8_t gateway[4]{};
        uint8_t dns1[4]{};
        uint8_t dns2[4]{};
        uint8_t padding2[2]{};
        uint16_t mtu = 0;
        uint8_t padding3[8]{};
        ProxySettings proxySettings;
        uint8_t padding4 = 0;
        ProxySettings proxySettingsCopy;
        uint8_t padding5[1297]{};
        uint8_t ssid[32]{};
        uint8_t padding6 = 0;
        uint8_t ssidLength = 0;
        uint8_t padding7[3]{};
        uint8_t encryption = 0;
        uint8_t padding8[3]{};
        uint8_t keyLength = 0;
        uint8_t unknown = 0;
        uint8_t padding9 = 0;
        uint8_t key[64]{};
        uint8_t padding10[236]{};
    };
    struct ConfigData {
        uint32_t version = 0;
        uint8_t connType = 0; // 0 none, 1 wifi, 2 wired (enum Dolphin IF_*)
        uint8_t linkTimeout = 0;
        uint8_t nwc24Permission = 0;
        uint8_t padding = 0;
        ConnectionSettings connection[3];
    };
#pragma pack(pop)
    static constexpr size_t CONFIG_SIZE = sizeof(ConfigData);

    ConfigData config{};
    uint32_t lockedFd = 0;
    std::string configPath = "nand/shared2/sys/net/02/config.dat";

    DeviceNetNcd() { LoadConfig(); }

    void ResetDefaults() {
        config = ConfigData{};
        config.connType = 2; // IF_WIRED... nota: enum Dolphin IF_NONE=0, IF_WIFI=1, IF_WIRED=2
        config.connection[0].flags = 1 | 2 | 4 | 32 | 128; // WIRED_IF|DNS_DHCP|IP_DHCP|TEST_OK|SELECTED
    }

    void LoadConfig() {
        FILE* f = std::fopen(configPath.c_str(), "rb");
        if (!f) { ResetDefaults(); return; }
        size_t got = std::fread(&config, 1, sizeof(config), f);
        std::fclose(f);
        if (got < sizeof(config)) ResetDefaults();
    }

    void PersistConfig() {
        std::error_code ec;
        std::filesystem::path p(configPath);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        FILE* f = std::fopen(configPath.c_str(), "wb");
        if (!f) return;
        std::fwrite(&config, 1, sizeof(config), f);
        std::fclose(f);
    }

    int32_t Open(const std::string&, uint32_t) override { return 0; }
    int32_t Close(int32_t) override { return 0; }
    int32_t Read(int32_t, uint8_t*, uint32_t) override { return -1; }
    int32_t Write(int32_t, const uint8_t*, uint32_t) override { return -1; }
    int32_t Seek(int32_t, int32_t, int32_t) override { return -1; }
    int32_t IOCtl(int32_t, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) override { return -4; }

    int32_t IOCtlV(int32_t fd, uint32_t cmd, uint32_t inCount, uint32_t outCount,
                   const std::vector<uint8_t*>& ptrs, const std::vector<uint32_t>& lens) override {
        auto InPtr = [&](uint32_t i) -> uint8_t* { return i < ptrs.size() ? ptrs[i] : nullptr; };
        auto InLen = [&](uint32_t i) -> uint32_t { return i < lens.size() ? lens[i] : 0; };
        auto OutPtr = [&](uint32_t i) -> uint8_t* { return (inCount + i) < ptrs.size() ? ptrs[inCount + i] : nullptr; };
        auto OutLen = [&](uint32_t i) -> uint32_t { return (inCount + i) < lens.size() ? lens[inCount + i] : 0; };
        uint32_t commonResult = 0;
        uint32_t commonVec = 0;
        switch (cmd) {
            case 1: { // LOCKWIRELESSDRIVER
                if (outCount < 1 || OutLen(0) < 8) return -4;
                if (lockedFd != 0) commonResult = (uint32_t)-4;
                else {
                    lockedFd = (uint32_t)fd;
                    SysWr32(OutPtr(0) + 4, (uint32_t)fd);
                }
                break;
            }
            case 2: { // UNLOCKWIRELESSDRIVER
                if (inCount < 1 || outCount < 1 || InLen(0) < 4 || OutLen(0) < 4) return -4;
                uint32_t handle = SysRd32(InPtr(0));
                if (handle == lockedFd) { lockedFd = 0; commonResult = 0; }
                else commonResult = (uint32_t)-3;
                break;
            }
            case 3: // GETCONFIG
                if (outCount < 1) return -4;
                if (OutPtr(0)) std::memcpy(OutPtr(0), &config, std::min<size_t>(OutLen(0), sizeof(config)));
                commonVec = 1;
                break;
            case 4: // SETCONFIG
                if (inCount < 1) return -4;
                if (InPtr(0)) std::memcpy(&config, InPtr(0), std::min<size_t>(InLen(0), sizeof(config)));
                break;
            case 5: // READCONFIG
                if (outCount < 1) return -4;
                LoadConfig();
                if (OutPtr(0)) std::memcpy(OutPtr(0), &config, std::min<size_t>(OutLen(0), sizeof(config)));
                commonVec = 1;
                break;
            case 6: // WRITECONFIG
                if (inCount < 1) return -4;
                if (InPtr(0)) std::memcpy(&config, InPtr(0), std::min<size_t>(InLen(0), sizeof(config)));
                PersistConfig();
                break;
            case 7: // GETLINKSTATUS (sempre collegato, wired)
                if (outCount < 1) return -4;
                if (OutPtr(0) && OutLen(0) >= 8) SysWr32(OutPtr(0) + 4, 3); // LINK_WIRED
                break;
            case 8: { // GETWIRELESSMACADDRESS
                if (outCount < 2) return -4;
                static const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
                if (OutPtr(1)) std::memcpy(OutPtr(1), mac, 6);
                break;
            }
            default: break;
        }
        if (outCount > commonVec && OutPtr(commonVec)) {
            SysWr32(OutPtr(commonVec), commonResult);
            if (commonVec == 1 && OutLen(commonVec) >= 8) SysWr32(OutPtr(commonVec) + 4, commonResult);
        }
        return 0;
    }
};

class IOSIPCServer {
private:
    std::shared_ptr<DeviceDiscInterface> diDevice;
    std::shared_ptr<DeviceFileSystem> fsDevice;
    std::shared_ptr<DeviceSysconfFile> sysconfDevice;
    std::shared_ptr<DeviceSettingFile> settingDevice;
    std::shared_ptr<DeviceES> esDevice;
    std::shared_ptr<DeviceUsbBt> usbBtDevice;
    std::shared_ptr<DeviceStm> stmDevice;
    std::shared_ptr<DeviceSdio> sdioDevice;
    std::shared_ptr<DeviceNetIPTop> netIpTopDevice;
    std::shared_ptr<DeviceNetKd> netKdDevice;
    std::shared_ptr<DeviceUsbOh0> usbOh0Device;
    std::shared_ptr<DeviceUsbHid> usbHidDevice;
    std::shared_ptr<DeviceUsbVen> usbVenDevice;
    std::shared_ptr<DeviceNetNcd> netNcdDevice;
    std::unordered_map<std::string, std::shared_ptr<IOSDevice>> devices;
    std::shared_ptr<IOSDevice> fallbackStub;
    std::unordered_map<int32_t, std::shared_ptr<IOSDevice>> openHandles;
    int32_t nextFd = 10;

public:
    WiiBtPadInput btPadInput[4]{};

    IOSIPCServer() {
        fallbackStub  = std::make_shared<DeviceGenericStub>();
        diDevice      = std::make_shared<DeviceDiscInterface>();
        fsDevice      = std::make_shared<DeviceFileSystem>();
        sysconfDevice = std::make_shared<DeviceSysconfFile>();
        settingDevice = std::make_shared<DeviceSettingFile>();
        esDevice      = std::make_shared<DeviceES>();
        usbBtDevice   = std::make_shared<DeviceUsbBt>();
        stmDevice     = std::make_shared<DeviceStm>();
        sdioDevice    = std::make_shared<DeviceSdio>();
        netIpTopDevice = std::make_shared<DeviceNetIPTop>();
        netKdDevice   = std::make_shared<DeviceNetKd>();
        netKdDevice->netTop = netIpTopDevice.get();
        usbOh0Device  = std::make_shared<DeviceUsbOh0>();
        usbHidDevice  = std::make_shared<DeviceUsbHid>();
        usbVenDevice  = std::make_shared<DeviceUsbVen>();
        netNcdDevice  = std::make_shared<DeviceNetNcd>();

        devices["/dev/di"]              = diDevice;
        devices["/dev/fs"]              = fsDevice;
        devices["/shared2/sys/SYSCONF"] = sysconfDevice;
        devices["/title/00000001/00000002/data/setting.txt"] = settingDevice;
        devices["/dev/es"]              = esDevice;
        devices["/dev/usb/oh1/57e/305"] = usbBtDevice;
        devices["/dev/usb/oh0/57e/305"] = usbBtDevice;
        devices["/dev/stm/immediate"]   = stmDevice;
        devices["/dev/stm/eventhook"]   = stmDevice;
        devices["/dev/usb/oh0"]         = usbOh0Device;
        devices["/dev/usb/ven"]         = usbVenDevice;
        devices["/dev/usb/hid"]         = usbHidDevice;
        devices["/dev/net/kd/request"]  = netKdDevice;
        devices["/dev/net/ip/top"]      = netIpTopDevice;
        devices["/dev/net/ncd"]         = netNcdDevice;
        devices["/dev/net/ncd/manage"]  = netNcdDevice;
        devices["/dev/sdio"]            = sdioDevice;
    }

    std::shared_ptr<DeviceUsbBt> GetUsbBt() const { return usbBtDevice; }
    std::shared_ptr<DeviceStm> GetStm() const { return stmDevice; }
    std::shared_ptr<DeviceNetIPTop> GetNetIpTop() const { return netIpTopDevice; }
    std::shared_ptr<DeviceSdio> GetSdio() const { return sdioDevice; }
    std::shared_ptr<DeviceUsbOh0> GetUsbOh0() const { return usbOh0Device; }
    std::shared_ptr<DeviceUsbHid> GetUsbHid() const { return usbHidDevice; }
    std::shared_ptr<DeviceUsbVen> GetUsbVen() const { return usbVenDevice; }
    std::shared_ptr<DeviceNetNcd> GetNetNcd() const { return netNcdDevice; }
    bool TriggerPowerEvent() { return stmDevice && stmDevice->TriggerEvent(WiiStmEvent::POWER); }
    bool TriggerResetEvent(bool holdReset = true) { return stmDevice && stmDevice->TriggerEvent(WiiStmEvent::RESET, holdReset); }
    void ReleaseResetButton() { if (stmDevice) stmDevice->resetHeld.store(false, std::memory_order_relaxed); }
    bool IsStmResetHeld() const { return stmDevice && stmDevice->resetHeld.load(std::memory_order_relaxed); }

    void AttachDisc(DiscImageReader* discReader) {
        diDevice->disc = discReader;
        esDevice->disc = discReader;
        esDevice->nandRoot = fsDevice->nandRoot;
    }

    void FlushUsbBt(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, std::vector<uint32_t>& outReadyReqs) {
        if (!usbBtDevice) return;
        while (!usbBtDevice->hciEventQueue.empty() && !usbBtDevice->pendingIntr.empty()) {
            auto pkt = std::move(usbBtDevice->hciEventQueue.front());
            usbBtDevice->hciEventQueue.pop_front();
            auto preq = usbBtDevice->pendingIntr.front();
            usbBtDevice->pendingIntr.pop_front();
            usbBtDevice->PushLog("[BT-FLUSH] intr req=" + HexStr(preq.reqAddr) + " len=" + std::to_string(pkt.size()) + " outLen=" + std::to_string(preq.outLen));
            uint8_t* dst = TranslatePtr(mem1, m1Sz, mem2, m2Sz, preq.outGuestAddr, preq.outLen);
            uint32_t copied = (uint32_t)std::min<size_t>(pkt.size(), preq.outLen);
            if (dst && copied > 0) std::memcpy(dst, pkt.data(), copied);
            if (IPCRequest* req = reinterpret_cast<IPCRequest*>(TranslatePtr(mem1, m1Sz, mem2, m2Sz, preq.reqAddr, sizeof(IPCRequest)))) {
                req->ret = (int32_t)WII_BYTESWAP32(copied);
                outReadyReqs.push_back(preq.reqAddr);
                ++usbBtDevice->aclReportsDelivered;
            }
        }
        while (!usbBtDevice->aclInQueue.empty() && !usbBtDevice->pendingAcl.empty()) {
            auto pkt = std::move(usbBtDevice->aclInQueue.front());
            usbBtDevice->aclInQueue.pop_front();
            auto preq = usbBtDevice->pendingAcl.front();
            usbBtDevice->pendingAcl.pop_front();
            uint8_t* dst = TranslatePtr(mem1, m1Sz, mem2, m2Sz, preq.outGuestAddr, preq.outLen);
            uint32_t copied = (uint32_t)std::min<size_t>(pkt.size(), preq.outLen);
            if (dst && copied > 0) std::memcpy(dst, pkt.data(), copied);
            if (IPCRequest* req = reinterpret_cast<IPCRequest*>(TranslatePtr(mem1, m1Sz, mem2, m2Sz, preq.reqAddr, sizeof(IPCRequest)))) {
                req->ret = (int32_t)WII_BYTESWAP32(copied);
                outReadyReqs.push_back(preq.reqAddr);
                ++usbBtDevice->aclReportsDelivered;
            }
        }
    }

    void FlushStm(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, std::vector<uint32_t>& outReadyReqs) {
        if (!stmDevice) return;
        if (uint32_t req = stmDevice->FlushPendingEvent(mem1, m1Sz, mem2, m2Sz)) {
            outReadyReqs.push_back(req);
        }
    }

    void PollUsbBt(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, uint64_t nowTbTicks, std::vector<uint32_t>& outReadyReqs) {
        if (usbBtDevice) {
            if (nowTbTicks - usbBtDevice->stateLogTick >= 60750000ULL) {
                usbBtDevice->stateLogTick = nowTbTicks;
                char sb[224];
                snprintf(sb, sizeof(sb),
                    "[BT-STATE] acl=%d ctrl=%d intr=%d iDcid=0x%04X cDcid=0x%04X mode=0x%02X pushes=%llu reports=%llu hciQ=%zu intrQ=%zu aclQ=%zu",
                    usbBtDevice->aclConnected ? 1 : 0, usbBtDevice->ctrlOpen ? 1 : 0, usbBtDevice->intrOpen ? 1 : 0,
                    usbBtDevice->intrDcid, usbBtDevice->ctrlDcid, usbBtDevice->reportMode,
                    (unsigned long long)usbBtDevice->periodicPushes,
                    (unsigned long long)usbBtDevice->aclReportsDelivered,
                    usbBtDevice->hciEventQueue.size(), usbBtDevice->pendingIntr.size(), usbBtDevice->pendingAcl.size());
                usbBtDevice->PushLog(sb);
            }
            // "Sempre collegato": se il gioco e' attivo e il link cade, il dongle continua a
            // proporre la connessione finche' il titolo non la riaccetta.
            if (usbBtDevice->sessionStarted && !usbBtDevice->aclConnected &&
                nowTbTicks - usbBtDevice->lastLinkAttemptTick >= 60750000ULL) {
                usbBtDevice->lastLinkAttemptTick = nowTbTicks;
                usbBtDevice->connRequested = true;
                usbBtDevice->hciEventQueue.push_back({
                    0x04, 0x0A,
                    usbBtDevice->pairedMac[0], usbBtDevice->pairedMac[1], usbBtDevice->pairedMac[2],
                    usbBtDevice->pairedMac[3], usbBtDevice->pairedMac[4], usbBtDevice->pairedMac[5],
                    0x04, 0x25, 0x00, 0x01
                });
                usbBtDevice->PushLog("[BT-LINK] Richiesta di riconnessione Wiimote");
            }
            if (usbBtDevice->aclConnected && usbBtDevice->intrOpen && (nowTbTicks - usbBtDevice->lastHidTick >= 506250ULL)) {
                usbBtDevice->lastHidTick = nowTbTicks;
                usbBtDevice->PushPeriodicInputReport(btPadInput[0]);
            }
            FlushUsbBt(mem1, m1Sz, mem2, m2Sz, outReadyReqs);
        }
        FlushStm(mem1, m1Sz, mem2, m2Sz, outReadyReqs);
    }

    bool ProcessRequest(uint8_t* wiiRam, uint32_t requestPhysicalAddr) {
        return ProcessRequest(wiiRam, 128 * 1024 * 1024, nullptr, 0, requestPhysicalAddr, nullptr);
    }

    bool ProcessRequest(uint8_t* mem1, size_t m1Sz, uint8_t* mem2, size_t m2Sz, uint32_t requestAddr,
                        std::vector<uint32_t>* outExtraCompleted = nullptr) {
        uint8_t* reqBytes = TranslatePtr(mem1, m1Sz, mem2, m2Sz, requestAddr, sizeof(IPCRequest));
        if (!reqBytes) return true;
        IPCRequest* req = reinterpret_cast<IPCRequest*>(reqBytes);

        uint32_t cmd = WII_BYTESWAP32(req->cmd);
        int32_t fd = (int32_t)WII_BYTESWAP32((uint32_t)req->fd);

        switch (static_cast<IOSCommand>(cmd)) {
            case IOSCommand::Open: {
                uint32_t pathPtr = WII_BYTESWAP32(req->open.path);
                const char* pathStr = reinterpret_cast<const char*>(TranslatePtr(mem1, m1Sz, mem2, m2Sz, pathPtr, 1));
                uint32_t mode = WII_BYTESWAP32(req->open.mode);
                std::string path = pathStr ? std::string(pathStr) : "";
                auto it = devices.find(path);
                std::shared_ptr<IOSDevice> dev;
                bool isNandFile = false;
                if (it != devices.end()) {
                    dev = it->second;
                } else if (path.rfind("/dev/sdio/", 0) == 0) {
                    dev = sdioDevice;
                } else if (path.rfind("/dev/usb/oh0/", 0) == 0) {
                    dev = usbOh0Device;
                } else if (path.rfind("/title/", 0) == 0 || path.rfind("/shared2/", 0) == 0 ||
                           path.rfind("/sys/", 0) == 0 || path.rfind("/tmp/", 0) == 0 ||
                           path.rfind("/meta/", 0) == 0 || path.rfind("/import/", 0) == 0 ||
                           path.rfind("/ticket/", 0) == 0) {
                    dev = fsDevice;
                    isNandFile = true;
                } else {
                    dev = fallbackStub;
                }
                int32_t openRes = dev->Open(path, mode);
                if (openRes < 0) {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)openRes);
                } else {
                    int32_t handle = nextFd++;
                    openHandles[handle] = dev;
                    dev->BindHandle(handle, path);
                    if (isNandFile) fsDevice->BindHandle(handle, path);
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)handle);
                }
                return true;
            }
            case IOSCommand::Close: {
                auto it = openHandles.find(fd);
                if (it != openHandles.end()) {
                    it->second->Close(fd);
                    openHandles.erase(it);
                    req->ret = 0;
                } else {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-1);
                }
                return true;
            }
            case IOSCommand::Read: {
                auto it = openHandles.find(fd);
                if (it != openHandles.end()) {
                    uint32_t dstPtr = WII_BYTESWAP32(req->read_write.data);
                    uint32_t len    = WII_BYTESWAP32(req->read_write.len);
                    uint8_t* dst    = TranslatePtr(mem1, m1Sz, mem2, m2Sz, dstPtr, len);
                    int32_t res     = it->second->Read(fd, dst, len);
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)res);
                } else {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-1);
                }
                return true;
            }
            case IOSCommand::Write: {
                auto it = openHandles.find(fd);
                if (it != openHandles.end()) {
                    uint32_t srcPtr = WII_BYTESWAP32(req->read_write.data);
                    uint32_t len    = WII_BYTESWAP32(req->read_write.len);
                    const uint8_t* src = TranslatePtr(mem1, m1Sz, mem2, m2Sz, srcPtr, len);
                    int32_t res = it->second->Write(fd, src, len);
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)res);
                } else {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-1);
                }
                return true;
            }
            case IOSCommand::Seek: {
                auto it = openHandles.find(fd);
                if (it != openHandles.end()) {
                    int32_t off = (int32_t)WII_BYTESWAP32((uint32_t)req->seek.offset);
                    int32_t org = (int32_t)WII_BYTESWAP32((uint32_t)req->seek.origin);
                    int32_t res = it->second->Seek(fd, off, org);
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)res);
                } else {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-1);
                }
                return true;
            }
            case IOSCommand::IOCtl: {
                auto it = openHandles.find(fd);
                if (it != openHandles.end()) {
                    uint32_t ioctlCode = WII_BYTESWAP32(req->ioctl.ioctl);
                    uint32_t inPtr  = WII_BYTESWAP32(req->ioctl.in_buf);
                    uint32_t inLen  = WII_BYTESWAP32(req->ioctl.in_len);
                    uint32_t outPtr = WII_BYTESWAP32(req->ioctl.out_buf);
                    uint32_t outLen = WII_BYTESWAP32(req->ioctl.out_len);
                    uint8_t* inBuf  = TranslatePtr(mem1, m1Sz, mem2, m2Sz, inPtr, inLen);
                    uint8_t* outBuf = TranslatePtr(mem1, m1Sz, mem2, m2Sz, outPtr, outLen);
                    if (stmDevice && it->second == stmDevice) {
                        if (ioctlCode == DeviceStm::IOCTL_EVENTHOOK) {
                            if (!stmDevice->HandleEventHook(requestAddr, outPtr, outLen, outBuf)) {
                                return false;
                            }
                            req->ret = 0;
                            return true;
                        }
                        if (ioctlCode == DeviceStm::IOCTL_RELEASE_EH) {
                            uint32_t releasedReq = stmDevice->ReleaseEventHook(mem1, m1Sz, mem2, m2Sz);
                            if (releasedReq != 0 && outExtraCompleted) outExtraCompleted->push_back(releasedReq);
                            if (outBuf && outLen > 0) std::memset(outBuf, 0, outLen);
                            req->ret = 0;
                            return true;
                        }
                    }
                    if (it->second == usbHidDevice || it->second == usbVenDevice) {
                        auto* v5 = static_cast<DeviceUsbV5Base*>(it->second.get());
                        if (ioctlCode == 1) { // GETDEVICECHANGE asincrono: pending fino a un cambio device
                            if (inLen != 0 || !outBuf || outLen != 0x180 || v5->HasDeviceChangeHook()) {
                                req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-4);
                                return true;
                            }
                            if (v5->hasPendingDeviceChanges) {
                                v5->hasPendingDeviceChanges = false;
                                req->ret = (int32_t)WII_BYTESWAP32((uint32_t)v5->FillDeviceChange(outBuf, outLen));
                                return true;
                            }
                            v5->ArmDeviceChangeHook(requestAddr);
                            return false;
                        }
                        if (ioctlCode == 2) { // SHUTDOWN: completa l'eventuale GETDEVICECHANGE pendente
                            if (inLen != 0 || outLen != 0) {
                                req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-4);
                                return true;
                            }
                            uint32_t pending = v5->CompleteDeviceChangeHook(mem1, m1Sz, mem2, m2Sz, 0);
                            if (pending != 0 && outExtraCompleted) outExtraCompleted->push_back(pending);
                            req->ret = 0;
                            return true;
                        }
                    }
                    it->second->ioctlInGuestAddr = inPtr;
                    it->second->ioctlOutGuestAddr = outPtr;
                    it->second->guestMem1 = mem1; it->second->guestMem1Size = m1Sz;
                    it->second->guestMem2 = mem2; it->second->guestMem2Size = m2Sz;
                    int32_t result = it->second->IOCtl(fd, ioctlCode, inBuf, inLen, outBuf, outLen);
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)result);
                } else {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-1);
                }
                return true;
            }
            case IOSCommand::IOCtlV: {
                auto it = openHandles.find(fd);
                if (it != openHandles.end()) {
                    uint32_t ioctlCode = WII_BYTESWAP32(req->ioctlv.ioctl);
                    uint32_t inCnt  = WII_BYTESWAP32(req->ioctlv.in_count);
                    uint32_t outCnt = WII_BYTESWAP32(req->ioctlv.out_count);
                    uint32_t vecPtr = WII_BYTESWAP32(req->ioctlv.vec_ptr);
                    uint32_t tot    = inCnt + outCnt;
                    std::vector<uint8_t*> ptrs;
                    std::vector<uint32_t> lens;
                    std::vector<uint32_t> addrs;
                    if (tot <= 32) {
                        IOVector* vecs = reinterpret_cast<IOVector*>(TranslatePtr(mem1, m1Sz, mem2, m2Sz, vecPtr, tot * sizeof(IOVector)));
                        if (vecs) {
                            for (uint32_t i = 0; i < tot; ++i) {
                                uint32_t d = WII_BYTESWAP32(vecs[i].data);
                                uint32_t l = WII_BYTESWAP32(vecs[i].len);
                                addrs.push_back(d);
                                ptrs.push_back(TranslatePtr(mem1, m1Sz, mem2, m2Sz, d, l));
                                lens.push_back(l);
                            }
                        }
                    }
                    if (it->second == usbBtDevice) {
                        usbBtDevice->PushLog("[BT-IOCTLV] req=" + HexStr(requestAddr) + " ioctl=" + std::to_string(ioctlCode) +
                            " in=" + std::to_string(inCnt) + " out=" + std::to_string(outCnt) + " ptrs=" + std::to_string(ptrs.size()) +
                            (ptrs.size() > 0 && ptrs[0] ? (" ep0=" + HexStr(ptrs[0][0])) : std::string()));
                        if (ioctlCode == 2 && inCnt >= 2 && outCnt >= 1 && ptrs.size() >= 3) {
                            if (usbBtDevice->hciEventQueue.empty()) {
                                usbBtDevice->pendingIntr.push_back({ requestAddr, addrs[inCnt], lens[inCnt] });
                                usbBtDevice->PushLog("[BT-INTR] pending queued req=" + HexStr(requestAddr) + " out=" + HexStr(addrs[inCnt]) + " len=" + std::to_string(lens[inCnt]));
                                return false;
                            }
                            auto pkt = std::move(usbBtDevice->hciEventQueue.front());
                            usbBtDevice->hciEventQueue.pop_front();
                            uint32_t copied = (uint32_t)std::min<size_t>(pkt.size(), lens[inCnt]);
                            if (ptrs[inCnt] && copied > 0) std::memcpy(ptrs[inCnt], pkt.data(), copied);
                            req->ret = (int32_t)WII_BYTESWAP32(copied);
                            return true;
                        }
                        if (ioctlCode == 1 && inCnt >= 2 && outCnt >= 1 && ptrs.size() >= 3 && ptrs[0]) {
                            uint8_t ep = ptrs[0][0];
                            if (ep == 0x82) {
                                if (usbBtDevice->aclInQueue.empty()) {
                                    usbBtDevice->pendingAcl.push_back({ requestAddr, addrs[inCnt], lens[inCnt] });
                                    usbBtDevice->PushLog("[BT-ACL] pending queued req=" + HexStr(requestAddr) + " out=" + HexStr(addrs[inCnt]) + " len=" + std::to_string(lens[inCnt]));
                                    return false;
                                }
                                auto pkt = std::move(usbBtDevice->aclInQueue.front());
                                usbBtDevice->aclInQueue.pop_front();
                                uint32_t copied = (uint32_t)std::min<size_t>(pkt.size(), lens[inCnt]);
                                if (ptrs[inCnt] && copied > 0) std::memcpy(ptrs[inCnt], pkt.data(), copied);
                                req->ret = (int32_t)WII_BYTESWAP32(copied);
                                return true;
                            } else {
                                usbBtDevice->HandleAclOut(ptrs[inCnt], lens[inCnt], btPadInput[0]);
                                req->ret = (int32_t)WII_BYTESWAP32(lens[inCnt]);
                                if (outExtraCompleted) FlushUsbBt(mem1, m1Sz, mem2, m2Sz, *outExtraCompleted);
                                return true;
                            }
                        }
                        if (ioctlCode == 0 && inCnt >= 6 && outCnt >= 1 && ptrs.size() >= 7) {
                            usbBtDevice->HandleHciCmd(ptrs[inCnt], lens[inCnt]);
                            req->ret = (int32_t)WII_BYTESWAP32(lens[inCnt]);
                            if (outExtraCompleted) FlushUsbBt(mem1, m1Sz, mem2, m2Sz, *outExtraCompleted);
                            return true;
                        }
                        usbBtDevice->PushLog("[BT-IOCTLV] FALLTHROUGH ioctl=" + std::to_string(ioctlCode) +
                            " in=" + std::to_string(inCnt) + " out=" + std::to_string(outCnt) + " ptrs=" + std::to_string(ptrs.size()));
                    }
                    it->second->ioctlvGuestAddrs = addrs;
                    it->second->guestMem1 = mem1; it->second->guestMem1Size = m1Sz;
                    it->second->guestMem2 = mem2; it->second->guestMem2Size = m2Sz;
                    int32_t result = it->second->IOCtlV(fd, ioctlCode, inCnt, outCnt, ptrs, lens);
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)result);
                } else {
                    req->ret = (int32_t)WII_BYTESWAP32((uint32_t)-1);
                }
                return true;
            }
            default:
                req->ret = 0;
                return true;
        }
    }
};

} // namespace WiiPort
