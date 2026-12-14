#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace WiiPort {

// -----------------------------------------------------------------------------
// Dati Mii Wii: record da 0x4A byte, database NAND RFL_DB.dat
// (/shared2/menu/FaceLib/RFL_DB.dat, 0x1F1E0 byte con CRC16 finale) e blocchi
// in memoria Wiimote (due blocchi da 752 byte a partire da 0x0FCA, usati da
// wiiuse/WPAD per leggere i Mii dal telecomando).
// -----------------------------------------------------------------------------
constexpr size_t MII_RECORD_SIZE = 0x4A;
constexpr size_t RFL_DB_SIZE = 0x1F1E0;
constexpr size_t RFL_DB_CRC_OFFSET = 0x1F1DE;
constexpr uint32_t WIIMOTE_MII_MEM_ADDR = 0x0FCA;
constexpr size_t WIIMOTE_MII_BLOCK_SIZE = 752; // 750 dati + 2 CRC
constexpr size_t WIIMOTE_MII_BLOCKS_SIZE = WIIMOTE_MII_BLOCK_SIZE * 2;

// CRC-16/CCITT modificato dei blocchi Mii (algoritmo di wiibrew "Mii Data"):
// MSB-first su ogni bit, poi 16 shift di augmentation.
inline uint16_t MiiCrc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        for (int bit = 7; bit >= 0; --bit) {
            uint16_t old = crc;
            crc = (uint16_t)(((crc << 1) | (uint16_t)((data[i] >> bit) & 1u)) ^
                             ((old & 0x8000u) ? 0x1021u : 0u));
        }
    }
    for (int i = 0; i < 16; ++i) {
        uint16_t old = crc;
        crc = (uint16_t)((crc << 1) ^ ((old & 0x8000u) ? 0x1021u : 0u));
    }
    return crc;
}

inline void MiiPutBe16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
inline void MiiPutBe32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
inline void MiiWriteUtf16Be(uint8_t* dst, const char* ascii, size_t maxChars) {
    size_t n = std::strlen(ascii);
    if (n > maxChars) n = maxChars;
    for (size_t i = 0; i < maxChars; ++i)
        MiiPutBe16(dst + i * 2, i < n ? (uint16_t)(uint8_t)ascii[i] : (uint16_t)0);
}

// Mii predefinito valido (slot 0): maschio, nome "WiiRecomp", valori di default
// documentati per le feature facciali, ID regolare editabile.
inline std::array<uint8_t, MII_RECORD_SIZE> MakeDefaultMii() {
    std::array<uint8_t, MII_RECORD_SIZE> m{};
    // 0x00: invalid0 isGirl0 month1 day1 favColor0 isFavorite1
    MiiPutBe16(&m[0x00], (uint16_t)((1u << 10) | (1u << 5) | 1u));
    MiiWriteUtf16Be(&m[0x02], "WiiRecomp", 10);
    m[0x16] = 64; // height
    m[0x17] = 64; // weight
    // 0x18: miiID = flag "normale" (bit31) | timestamp/4 deterministico
    MiiPutBe32(&m[0x18], 0x80000000u | 0x0F0F0F0Fu);
    // 0x1C: systemID dal MAC sintetico 02:00:00:00:00:01 usato nel runtime
    m[0x1C] = (uint8_t)(0x02 + 0x00 + 0x00);
    m[0x1D] = 0x00;
    m[0x1E] = 0x00;
    m[0x1F] = 0x01;
    MiiPutBe16(&m[0x20], 0x0000); // viso/pelle/feature di default, mingle attivo
    MiiPutBe16(&m[0x22], 0x0000); // capelli tipo 0 colore 0
    // Sopracciglia: tipo0 rotazione6 colore0 size4 vert10 spacing2
    MiiPutBe32(&m[0x24], (6u << 22) | (4u << 9) | (10u << 4) | 2u);
    // Occhi: tipo0 vert12 colore0 size4 spacing2
    MiiPutBe32(&m[0x28], (12u << 16) | (4u << 9) | (2u << 5));
    MiiPutBe16(&m[0x2C], (uint16_t)((4u << 8) | (9u << 3)));  // naso: size4 vert9
    MiiPutBe16(&m[0x2E], (uint16_t)((4u << 5) | 13u));        // labbra: size4 vert13
    MiiPutBe16(&m[0x30], (uint16_t)((4u << 5) | 10u));        // occhiali: size4 vert10
    MiiPutBe16(&m[0x32], (uint16_t)((4u << 5) | 10u));        // baffi/barba: size4 vert10
    MiiPutBe16(&m[0x34], (uint16_t)((4u << 11) | (20u << 6) | (2u << 1))); // neo spento
    MiiWriteUtf16Be(&m[0x36], "WiiRecomp", 10);
    return m;
}

inline bool IsEmptyMiiSlot(const uint8_t* mii) {
    return !mii || (mii[0x02] == 0 && mii[0x03] == 0); // nome vuoto = slot libero
}

// Database NAND completo (0x1F1E0 byte): 'RNOD' + bitmap parade + record Mii,
// area parade 'RNHD' azzerata, CRC16 finale su tutti i byte precedenti.
inline std::vector<uint8_t> BuildRflDb(const std::vector<std::array<uint8_t, MII_RECORD_SIZE>>& miis) {
    std::vector<uint8_t> db(RFL_DB_SIZE, 0);
    std::memcpy(&db[0], "RNOD", 4);
    size_t slots = std::min<size_t>(miis.size(), 100);
    for (size_t i = 0; i < slots; ++i)
        std::memcpy(&db[6 + i * MII_RECORD_SIZE], miis[i].data(), MII_RECORD_SIZE);
    std::memcpy(&db[0x1D00], "RNHD", 4);
    uint16_t crc = MiiCrc16(db.data(), RFL_DB_CRC_OFFSET);
    MiiPutBe16(&db[RFL_DB_CRC_OFFSET], crc);
    return db;
}

// Due blocchi da 752 byte per la memoria del Wiimote (header 'RNCD',
// bitmap parade, dati Mii in slot 0, CRC16 su 750 byte in coda a ciascun blocco).
inline std::array<uint8_t, WIIMOTE_MII_BLOCKS_SIZE> BuildWiimoteMiiBlocks(
    const std::array<uint8_t, MII_RECORD_SIZE>& firstMii) {
    std::array<uint8_t, WIIMOTE_MII_BLOCKS_SIZE> blocks{};
    for (size_t b = 0; b < 2; ++b) {
        uint8_t* blk = blocks.data() + b * WIIMOTE_MII_BLOCK_SIZE;
        std::memcpy(blk, "RNCD", 4);
        std::memcpy(blk + 6, firstMii.data(), MII_RECORD_SIZE);
        uint16_t crc = MiiCrc16(blk, 750);
        MiiPutBe16(blk + 750, crc);
    }
    return blocks;
}

} // namespace WiiPort
