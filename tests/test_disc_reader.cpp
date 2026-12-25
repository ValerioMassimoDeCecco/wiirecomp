// Test per la lettura di dischi Wii/GameCube da percorsi unita' (lettore fisico o ISO virtuale).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "wbfs_reader.hpp"

using namespace WiiPort;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        std::exit(1); \
    } \
} while (0)

namespace {

void WriteFileBytes(const char* path, const std::vector<uint8_t>& bytes) {
    FILE* f = std::fopen(path, "wb");
    CHECK(f != nullptr);
    if (!bytes.empty()) CHECK(std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size());
    std::fclose(f);
}

void TestDevicePaths() {
#ifdef _WIN32
    CHECK(DiscImageReader::IsDevicePath("D:"));
    CHECK(DiscImageReader::IsDevicePath("D:\\"));
    CHECK(DiscImageReader::IsDevicePath("D:/"));
    CHECK(DiscImageReader::IsDevicePath("\\\\.\\D:"));
    CHECK(!DiscImageReader::IsDevicePath("D:\\game.iso"));
    CHECK(!DiscImageReader::IsDevicePath("\\\\?\\D:\\game.iso"));
    CHECK(!DiscImageReader::IsDevicePath("game.iso"));

    CHECK(DiscImageReader::NormalizePath("D:") == "\\\\.\\D:");
    CHECK(DiscImageReader::NormalizePath("D:\\") == "\\\\.\\D:");
    CHECK(DiscImageReader::NormalizePath("\\\\.\\D:") == "\\\\.\\D:");
    CHECK(DiscImageReader::NormalizePath("D:\\game.iso") == "D:\\game.iso");
#else
    CHECK(DiscImageReader::IsDevicePath("/dev/sr0"));
    CHECK(DiscImageReader::IsDevicePath("/dev/cdrom"));
    CHECK(!DiscImageReader::IsDevicePath("/tmp/game.iso"));
    CHECK(!DiscImageReader::IsDevicePath("game.iso"));
    CHECK(DiscImageReader::NormalizePath("/dev/sr0") == "/dev/sr0");
    CHECK(DiscImageReader::NormalizePath("game.iso") == "game.iso");
#endif
    std::printf("ok: device paths\n");
}

void TestSectorAlignedRead() {
    const char* path = "test_disc_sector.bin";
    const size_t fileSize = 5 * 2048 + 123;
    std::vector<uint8_t> data(fileSize);
    for (size_t i = 0; i < fileSize; ++i) data[i] = (uint8_t)((i * 37 + 11) & 0xFF);
    WriteFileBytes(path, data);

#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
#else
    int h = ::open(path, O_RDONLY | O_CLOEXEC);
    CHECK(h >= 0);
#endif
    std::vector<uint8_t> got(5000);
    CHECK(DiscImageReader::RawSectorRead(h, 37, got.data(), (uint32_t)got.size()));
    CHECK(std::memcmp(got.data(), data.data() + 37, got.size()) == 0);

    uint8_t hdr[0x24] = {};
    CHECK(DiscImageReader::RawSectorRead(h, 0, hdr, sizeof(hdr)));
    CHECK(std::memcmp(hdr, data.data(), sizeof(hdr)) == 0);

    std::vector<uint8_t> sector(2048);
    CHECK(DiscImageReader::RawSectorRead(h, 2048, sector.data(), 2048));
    CHECK(std::memcmp(sector.data(), data.data() + 2048, 2048) == 0);

#ifdef _WIN32
    CloseHandle(h);
#else
    ::close(h);
#endif
    std::filesystem::remove(path);
    std::printf("ok: sector aligned read\n");
}

void PutBE32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off] = (uint8_t)(v >> 24);
    b[off + 1] = (uint8_t)(v >> 16);
    b[off + 2] = (uint8_t)(v >> 8);
    b[off + 3] = (uint8_t)v;
}

void TestIsDiscImageMagic() {
    const char* path = "test_disc_magic.bin";
    std::vector<uint8_t> img(0x100, 0);
    PutBE32(img, 0x18, 0x5D1C9EA3u);
    WriteFileBytes(path, img);
    CHECK(DiscImageReader::IsDiscImage(path));

    std::fill(img.begin(), img.end(), 0);
    PutBE32(img, 0x1C, 0xC2339F3Du);
    WriteFileBytes(path, img);
    CHECK(DiscImageReader::IsDiscImage(path));

    std::fill(img.begin(), img.end(), 0);
    std::memcpy(img.data(), "WBFS", 4);
    WriteFileBytes(path, img);
    CHECK(DiscImageReader::IsDiscImage(path));

    std::fill(img.begin(), img.end(), 0);
    WriteFileBytes(path, img);
    CHECK(!DiscImageReader::IsDiscImage(path));
    std::filesystem::remove(path);
    std::printf("ok: disc magic\n");
}

void TestOpenSyntheticGameCubeIso() {
    const char* path = "test_disc_gc.bin";
    std::vector<uint8_t> img(0x3000, 0);
    std::memcpy(img.data(), "GZLE01", 6);
    const char* title = "Synthetic Test Game";
    std::memcpy(img.data() + 0x20, title, std::strlen(title));
    PutBE32(img, 0x1C, 0xC2339F3Du);
    PutBE32(img, 0x420, 0x1000); // offset DOL
    WriteFileBytes(path, img);

    DiscImageReader disc;
    CHECK(disc.Open(path));
    CHECK(disc.isOpen && !disc.isWiiDisc);
    CHECK(disc.gameId == "GZLE01");
    CHECK(disc.gameTitle == "Synthetic Test Game");
    disc.Close();
    std::filesystem::remove(path);
    std::printf("ok: synthetic GameCube image open\n");
}

void TestReadRawDiscHeader() {
    const char* path = "test_raw_header.bin";
    std::vector<uint8_t> img(0x200, 0);
    std::memcpy(img.data(), "RZDE01", 6);
    const char* wiiTitle = "Wii Synthetic Title";
    std::memcpy(img.data() + 0x20, wiiTitle, std::strlen(wiiTitle));
    PutBE32(img, 0x18, 0x5D1C9EA3u);
    WriteFileBytes(path, img);

    DiscImageReader::DiscHeaderInfo info;
    CHECK(DiscImageReader::ReadRawDiscHeader(path, info));
    CHECK(info.isWii);
    CHECK(info.gameId == "RZDE01");
    CHECK(info.gameTitle == "Wii Synthetic Title");

    std::fill(img.begin(), img.end(), 0);
    std::memcpy(img.data(), "GALE01", 6);
    const char* gcTitle = "GameCube Synthetic Title";
    std::memcpy(img.data() + 0x20, gcTitle, std::strlen(gcTitle));
    PutBE32(img, 0x1C, 0xC2339F3Du);
    WriteFileBytes(path, img);
    CHECK(DiscImageReader::ReadRawDiscHeader(path, info));
    CHECK(!info.isWii);
    CHECK(info.gameId == "GALE01");
    CHECK(info.gameTitle == "GameCube Synthetic Title");

    std::fill(img.begin(), img.end(), 0);
    WriteFileBytes(path, img);
    CHECK(!DiscImageReader::ReadRawDiscHeader(path, info));
    std::filesystem::remove(path);
    std::printf("ok: raw disc header\n");
}

} // namespace

int main() {
    TestDevicePaths();
    TestSectorAlignedRead();
    TestIsDiscImageMagic();
    TestReadRawDiscHeader();
    TestOpenSyntheticGameCubeIso();
    std::printf("ALL DISC READER TESTS PASSED\n");
    return 0;
}
