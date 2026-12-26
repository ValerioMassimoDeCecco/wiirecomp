#pragma once

#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

inline constexpr char kStudioVersion[] = "0.4.17";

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

// "v0.4.18" -> "0.4.18" per l'intestazione della scheda di aggiornamento.
inline std::string StudioDisplayVersion(std::string_view tag) {
    if (!tag.empty() && (tag.front() == 'v' || tag.front() == 'V')) tag.remove_prefix(1);
    return std::string(tag);
}

// Accetta "sha256:<64 cifre esadecimali>" (prefisso e cifre senza distinzione di
// maiuscole/minuscole) e restituisce le 64 cifre minuscole senza prefisso.
inline std::optional<std::string> ParseSha256Digest(std::string_view digest) {
    constexpr std::string_view kPrefix = "sha256:";
    if (digest.size() != kPrefix.size() + 64) return std::nullopt;
    for (size_t i = 0; i < kPrefix.size(); ++i) {
        const unsigned char c = (unsigned char)digest[i];
        if (std::tolower(c) != (unsigned char)kPrefix[i]) return std::nullopt;
    }
    std::string hex;
    hex.reserve(64);
    for (size_t i = kPrefix.size(); i < digest.size(); ++i) {
        const unsigned char c = (unsigned char)digest[i];
        if (!std::isxdigit(c)) return std::nullopt;
        hex.push_back((char)std::tolower(c));
    }
    return hex;
}

namespace studio_json_detail {

struct Value {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolean = false;
    std::string token;
    std::vector<Value> items;
    std::vector<std::pair<std::string, Value>> fields;

    const Value* Find(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& field : fields) {
            if (field.first == key) return &field.second;
        }
        return nullptr;
    }
};

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    bool Parse(Value& out) {
        SkipWhitespace();
        if (!ParseValue(out, 0)) return false;
        SkipWhitespace();
        return pos_ == input_.size();
    }

private:
    static constexpr int kMaxDepth = 64;

    void SkipWhitespace() {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }

    bool Consume(char expected) {
        if (pos_ >= input_.size() || input_[pos_] != expected) return false;
        ++pos_;
        return true;
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back((char)cp);
        } else if (cp <= 0x7FF) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(uint32_t& value) {
        if (pos_ + 4 > input_.size()) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const unsigned char c = (unsigned char)input_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
            else return false;
        }
        value = v;
        return true;
    }

    bool ParseString(std::string& out) {
        if (!Consume('"')) return false;
        out.clear();
        while (pos_ < input_.size()) {
            const unsigned char c = (unsigned char)input_[pos_++];
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') {
                out.push_back((char)c);
                continue;
            }
            if (pos_ >= input_.size()) return false;
            const char esc = input_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!ParseHex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') return false;
                        pos_ += 2;
                        uint32_t low = 0;
                        if (!ParseHex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return false;
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool ParseNumber(std::string& out) {
        const size_t start = pos_;
        if (pos_ < input_.size() && input_[pos_] == '-') ++pos_;
        if (pos_ >= input_.size()) return false;
        if (input_[pos_] == '0') {
            ++pos_;
        } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            ++pos_;
            const size_t digits = pos_;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
            if (pos_ == digits) return false;
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            const size_t digits = pos_;
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
            if (pos_ == digits) return false;
        }
        out.assign(input_.substr(start, pos_ - start));
        return true;
    }

    bool ParseLiteral(std::string_view literal) {
        if (input_.substr(pos_, literal.size()) != literal) return false;
        pos_ += literal.size();
        return true;
    }

    bool ParseValue(Value& out, int depth) {
        if (depth > kMaxDepth) return false;
        SkipWhitespace();
        if (pos_ >= input_.size()) return false;
        const char c = input_[pos_];
        if (c == '{') {
            ++pos_;
            out.kind = Value::Kind::Object;
            out.fields.clear();
            SkipWhitespace();
            if (pos_ < input_.size() && input_[pos_] == '}') {
                ++pos_;
                return true;
            }
            for (;;) {
                SkipWhitespace();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWhitespace();
                if (!Consume(':')) return false;
                Value child;
                if (!ParseValue(child, depth + 1)) return false;
                out.fields.emplace_back(std::move(key), std::move(child));
                SkipWhitespace();
                if (pos_ < input_.size() && input_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (Consume('}')) return true;
                return false;
            }
        }
        if (c == '[') {
            ++pos_;
            out.kind = Value::Kind::Array;
            out.items.clear();
            SkipWhitespace();
            if (pos_ < input_.size() && input_[pos_] == ']') {
                ++pos_;
                return true;
            }
            for (;;) {
                Value child;
                if (!ParseValue(child, depth + 1)) return false;
                out.items.push_back(std::move(child));
                SkipWhitespace();
                if (pos_ < input_.size() && input_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (Consume(']')) return true;
                return false;
            }
        }
        if (c == '"') {
            out.kind = Value::Kind::String;
            return ParseString(out.token);
        }
        if (c == 't') {
            out.kind = Value::Kind::Bool;
            out.boolean = true;
            return ParseLiteral("true");
        }
        if (c == 'f') {
            out.kind = Value::Kind::Bool;
            out.boolean = false;
            return ParseLiteral("false");
        }
        if (c == 'n') {
            out.kind = Value::Kind::Null;
            return ParseLiteral("null");
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            out.kind = Value::Kind::Number;
            return ParseNumber(out.token);
        }
        return false;
    }

    std::string_view input_;
    size_t pos_ = 0;
};

inline std::optional<unsigned long long> ParseUnsignedInteger(const Value& value) {
    if (value.kind != Value::Kind::Number || value.token.empty()) return std::nullopt;
    unsigned long long result = 0;
    for (char c : value.token) {
        if (c < '0' || c > '9') return std::nullopt;
        const unsigned digit = (unsigned)(c - '0');
        if (result > (std::numeric_limits<unsigned long long>::max() - digit) / 10) return std::nullopt;
        result = result * 10 + digit;
    }
    return result;
}

} // namespace studio_json_detail

struct StudioReleaseAsset {
    std::string name;
    std::optional<unsigned long long> size;
    std::optional<std::string> sha256; // 64 cifre esadecimali minuscole, senza prefisso
};

struct StudioReleaseInfo {
    std::string tag;
    std::vector<StudioReleaseAsset> assets;
};

// Analizza il JSON di una release GitHub: tag_name e metadati (nome, size, digest)
// di tutti gli asset, così da isolvere quello con il nome esatto dell'installer.
inline std::optional<StudioReleaseInfo> ParseStudioRelease(std::string_view json) {
    studio_json_detail::Value root;
    studio_json_detail::Parser parser(json);
    if (!parser.Parse(root) || root.kind != studio_json_detail::Value::Kind::Object) return std::nullopt;
    const auto* tag = root.Find("tag_name");
    if (!tag || tag->kind != studio_json_detail::Value::Kind::String || tag->token.empty()) return std::nullopt;
    StudioReleaseInfo release;
    release.tag = tag->token;
    const auto* assets = root.Find("assets");
    if (assets) {
        if (assets->kind != studio_json_detail::Value::Kind::Array) return std::nullopt;
        for (const auto& item : assets->items) {
            if (item.kind != studio_json_detail::Value::Kind::Object) continue;
            const auto* name = item.Find("name");
            if (!name || name->kind != studio_json_detail::Value::Kind::String) continue;
            StudioReleaseAsset asset;
            asset.name = name->token;
            if (const auto* size = item.Find("size")) asset.size = studio_json_detail::ParseUnsignedInteger(*size);
            if (const auto* digest = item.Find("digest")) {
                if (digest->kind == studio_json_detail::Value::Kind::String) {
                    asset.sha256 = ParseSha256Digest(digest->token);
                }
            }
            release.assets.push_back(std::move(asset));
        }
    }
    return release;
}

inline const StudioReleaseAsset* FindStudioReleaseAsset(const StudioReleaseInfo& release, std::string_view name) {
    for (const auto& asset : release.assets) {
        if (asset.name == name) return &asset;
    }
    return nullptr;
}

// Formattazione italiana con una cifra decimale e unità MiB (es. "31,4 MB").
inline std::string FormatStudioMegabytes(unsigned long long bytes) {
    constexpr unsigned long long kUnit = 1024ull * 1024ull;
    const unsigned long long tenths = (bytes * 10ull + kUnit / 2ull) / kUnit;
    return std::to_string(tenths / 10ull) + "," + std::to_string(tenths % 10ull) + " MB";
}

// Stima del tempo rimanente in italiano, basata sulla velocità media finora.
inline std::string FormatStudioEta(unsigned long long remainingBytes, unsigned long long receivedBytes,
                                   unsigned long long elapsedMs) {
    if (remainingBytes == 0) return "pochi secondi rimanenti";
    if (receivedBytes == 0 || elapsedMs == 0) return "calcolo del tempo rimanente";
    const double seconds = (double)remainingBytes * ((double)elapsedMs / 1000.0) / (double)receivedBytes;
    unsigned long long s = (unsigned long long)std::ceil(seconds);
    if (s < 1) s = 1;
    if (s < 60) return "circa " + std::to_string(s) + " s rimanenti";
    if (s < 3600) return "circa " + std::to_string((s + 59) / 60) + " min rimanenti";
    return "circa " + std::to_string((s + 3599) / 3600) + " h rimanenti";
}
