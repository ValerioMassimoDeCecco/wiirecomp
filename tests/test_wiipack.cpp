// Regression test for include/wiipack.hpp (Dol embedding, disc path embedding, tamper/corruption checks).

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "wiipack.hpp"

using namespace WiiPort;

namespace {

int g_failures = 0;

void Check(bool cond, const char* what, int line) {
    if (!cond) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

} // namespace

int main() {
    std::error_code ec;
    // Use a working-directory scratch folder: unlike %TEMP%, it is always writable
    // (some sandboxed Windows environments deny writes outside the project tree).
    const auto tmpDir = std::filesystem::current_path(ec) / "wiipack_test_tmp";
    std::filesystem::create_directories(tmpDir, ec);

    const std::vector<uint8_t> fakeStub = { 'M', 'Z', 0x90, 0x00, 0x03, 0x00, 0x00, 0x00 };

    // 1. Embedded .dol pack/unpack round-trip.
    {
        const auto inDol = tmpDir / "sample.dol";
        const auto outExe = tmpDir / "sample_Windows.exe";
        std::vector<uint8_t> dolData(512, 0xAB);
        dolData[0] = 0x00; dolData[1] = 0x00; dolData[2] = 0x01; dolData[3] = 0x00;
        {
            std::ofstream f(inDol, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(dolData.data()), (std::streamsize)dolData.size());
            f.close(); // Windows: release the handle before the packer reopens the input
        }

        std::wstring err;
        CHECK(WritePackedExecutable(fakeStub.data(), fakeStub.size(), outExe, inDol, err));
        CHECK(err.empty());

        WiiPackPayload payload;
        CHECK(ReadPackedPayload(outExe, payload));
        CHECK(payload.kind == WiiPackKind::EmbeddedDol);
        CHECK(payload.dolBytes == dolData);
    }

    // 2. Disc path (.wbfs) pack/unpack round-trip.
    {
        const auto inWbfs = tmpDir / "Mario Kart Wii.wbfs";
        const auto outExe = tmpDir / "Mario Kart Wii_Windows.exe";
        {
            std::ofstream f(inWbfs, std::ios::binary | std::ios::trunc);
            f << "WBFS";
            f.close();
        }

        std::wstring err;
        CHECK(WritePackedExecutable(fakeStub.data(), fakeStub.size(), outExe, inWbfs, err));
        CHECK(err.empty());

        WiiPackPayload payload;
        CHECK(ReadPackedPayload(outExe, payload));
        CHECK(payload.kind == WiiPackKind::DiscPath);
        CHECK(payload.discPathUtf8.find("Mario Kart Wii.wbfs") != std::string::npos);
    }

    // 3. Rejects unsupported extension and truncated/corrupted footer.
    {
        const auto badExe = tmpDir / "bad.exe";
        {
            std::ofstream f(badExe, std::ios::binary | std::ios::trunc);
            f << "not a wii file";
        }
        std::wstring err;
        CHECK(!WritePackedExecutable(fakeStub.data(), fakeStub.size(), tmpDir / "x.exe", badExe, err));
        CHECK(!err.empty());

        WiiPackPayload payload;
        CHECK(!ReadPackedPayload(badExe, payload));
    }

    std::filesystem::remove_all(tmpDir, ec);

    if (g_failures != 0) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("wiipack: all checks passed\n");
    return 0;
}
