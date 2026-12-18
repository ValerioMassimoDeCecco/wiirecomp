#include "../src/gui/build_log.hpp"

int main() {
    if (!DecodeOutputLine("").empty()) return 1;
    if (DecodeOutputLine("caff\xC3\xA8") != L"caff\u00e8") return 2;
    const char invalid[] = "\xFF";
    wchar_t expected = 0;
    if (!MultiByteToWideChar(CP_OEMCP, 0, invalid, 1, &expected, 1)) return 3;
    if (DecodeOutputLine(invalid) != std::wstring(1, expected)) return 4;
    return 0;
}
