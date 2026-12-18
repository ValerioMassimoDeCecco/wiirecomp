#pragma once

#include <windows.h>
#include <string>

inline std::wstring DecodeOutputLine(const std::string& line) {
    if (line.empty()) return {};
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int size = MultiByteToWideChar(codePage, flags, line.data(), (int)line.size(), nullptr, 0);
    if (!size) {
        codePage = CP_OEMCP;
        flags = 0;
        size = MultiByteToWideChar(codePage, flags, line.data(), (int)line.size(), nullptr, 0);
    }
    std::wstring result(size, L'\0');
    if (size) MultiByteToWideChar(codePage, flags, line.data(), (int)line.size(), result.data(), size);
    return result;
}
