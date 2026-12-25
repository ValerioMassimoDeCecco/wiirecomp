#pragma once

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdint>
#endif
#include <string>
#include <string_view>

enum class BuildLogLevel : unsigned { Info = 1, Warning = 2, Error = 4 };

inline bool IsBuildDiagnostic(std::wstring_view line, std::wstring_view word) {
    size_t pos = 0;
    while ((pos = line.find(word, pos)) != std::wstring_view::npos) {
        const size_t end = pos + word.size();
        const bool start = pos == 0 || line[pos - 1] == L' ' || line[pos - 1] == L'\t' || line[pos - 1] == L':';
        if (start && end < line.size()) {
            if (line[end] == L':') return true;
            if (line[end] == L' ' || line[end] == L'\t') {
                size_t code = line.find_first_not_of(L" \t", end);
                size_t colon = code == line.npos ? code : line.find(L':', code);
                if (colon != line.npos && colon - code <= 12) {
                    bool digit = false;
                    for (size_t i = code; i < colon; ++i) {
                        const wchar_t c = line[i];
                        if (c >= L'0' && c <= L'9') digit = true;
                        else if (!(c >= L'a' && c <= L'z') && c != L'#') { digit = false; break; }
                    }
                    if (digit) return true;
                }
            }
        }
        pos = end;
    }
    return false;
}

inline BuildLogLevel ClassifyBuildLogLine(std::wstring_view text) {
    std::wstring line(text);
    for (wchar_t& c : line) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    const size_t first = line.find_first_not_of(L" \t");
    if (first == line.npos) return BuildLogLevel::Info;
    const std::wstring_view s = std::wstring_view(line).substr(first);
    if (s.starts_with(L"[errore]") || s.starts_with(L"[error]") ||
        s.starts_with(L"[fatale]") || s.starts_with(L"[fatal]")) return BuildLogLevel::Error;
    if (s.starts_with(L"[attenzione]") || s.starts_with(L"[warning]") ||
        s.starts_with(L"[warn]") || s.starts_with(L"[avviso]")) return BuildLogLevel::Warning;
    if (s.starts_with(L"[info]")) return BuildLogLevel::Info;
    if (s.starts_with(L"cmake error") || s.starts_with(L"build failed") ||
        s.starts_with(L"compilazione non riuscita") || IsBuildDiagnostic(s, L"error") ||
        IsBuildDiagnostic(s, L"errore")) return BuildLogLevel::Error;
    if (s.starts_with(L"cmake warning") || IsBuildDiagnostic(s, L"warning") ||
        IsBuildDiagnostic(s, L"avviso") || IsBuildDiagnostic(s, L"attenzione")) return BuildLogLevel::Warning;
    const size_t exitCode = s.find(L"exitcode=");
    if (exitCode != s.npos && exitCode + 9 < s.size() && s[exitCode + 9] >= L'1' && s[exitCode + 9] <= L'9')
        return BuildLogLevel::Error;
    if (s.ends_with(L" fallito") || s.ends_with(L" fallita!") || s.ends_with(L" non riuscita!"))
        return BuildLogLevel::Error;
    return BuildLogLevel::Info;
}

inline std::wstring DecodeOutputLine(const std::string& line) {
    if (line.empty()) return {};
#ifdef _WIN32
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
#else
    // UTF-8 -> wchar_t (U+FFFD per byte non validi, come CP_OEMCP su Windows).
    std::wstring out;
    out.reserve(line.size());
    for (size_t i = 0; i < line.size();) {
        const uint8_t c = (uint8_t)line[i];
        uint32_t cp = 0xFFFD;
        size_t len = 1;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < line.size() && ((uint8_t)line[i + 1] & 0xC0) == 0x80) {
            cp = ((uint32_t)(c & 0x1F) << 6) | ((uint8_t)line[i + 1] & 0x3F); len = 2;
            if (cp < 0x80) cp = 0xFFFD;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < line.size() &&
                   ((uint8_t)line[i + 1] & 0xC0) == 0x80 && ((uint8_t)line[i + 2] & 0xC0) == 0x80) {
            cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)((uint8_t)line[i + 1] & 0x3F) << 6) |
                 ((uint8_t)line[i + 2] & 0x3F); len = 3;
            if (cp < 0x800) cp = 0xFFFD;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < line.size() &&
                   ((uint8_t)line[i + 1] & 0xC0) == 0x80 && ((uint8_t)line[i + 2] & 0xC0) == 0x80 &&
                   ((uint8_t)line[i + 3] & 0xC0) == 0x80) {
            cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)((uint8_t)line[i + 1] & 0x3F) << 12) |
                 ((uint32_t)((uint8_t)line[i + 2] & 0x3F) << 6) | ((uint8_t)line[i + 3] & 0x3F); len = 4;
            if (cp < 0x10000 || cp > 0x10FFFF) cp = 0xFFFD;
        }
        out.push_back((wchar_t)cp);
        i += len;
    }
    return out;
#endif
}
