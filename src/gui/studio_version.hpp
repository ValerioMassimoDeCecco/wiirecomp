#pragma once

#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

inline constexpr char kStudioVersion[] = "0.4.15";

inline std::optional<std::array<unsigned, 3>> ParseStudioVersion(std::string_view text) {
    if (!text.empty() && text.front() == 'v') text.remove_prefix(1);
    std::array<unsigned, 3> parts{};
    for (size_t i = 0; i < parts.size(); ++i) {
        const char* end = text.data() + text.size();
        auto result = std::from_chars(text.data(), end, parts[i]);
        if (result.ec != std::errc{}) return std::nullopt;
        if (i == parts.size() - 1) {
            if (result.ptr != end) return std::nullopt;
        } else {
            if (result.ptr == end || *result.ptr != '.') return std::nullopt;
            text.remove_prefix((size_t)(result.ptr - text.data()) + 1);
        }
    }
    return parts;
}

inline std::optional<std::string> StudioInstallerPath(std::string_view tag) {
    if (!ParseStudioVersion(tag)) return std::nullopt;
    return "/ValerioMassimoDeCecco/wiirecomp/releases/download/" + std::string(tag) +
           "/WiiRecomp_Studio_Setup.exe";
}
