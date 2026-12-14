#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace WiiPort {

// -----------------------------------------------------------------------------
// U8 archive reader (`.arc` / U8 filesystem used inside Wii disc files).
// Header: magic "U8\x1a\x01", node-table size, total size, data offset.
// Nodes are 12 bytes: {type<<24 | nameOffset, nextOrSize, parentOrDataOffset}.
// Directory nodes carry the index just past their subtree in nextOrSize and
// the parent index in parentOrDataOffset; file nodes carry their size and
// their offset relative to the data area.
// -----------------------------------------------------------------------------
class U8Archive {
public:
    struct Entry {
        std::string path;
        bool isDir = false;
        uint32_t dataOffset = 0; // absolute file offset (files only)
        uint32_t size = 0;
    };

    std::vector<Entry> entries;
    std::string error;

    bool Open(const uint8_t* data, size_t size) {
        entries.clear();
        error.clear();
        buffer.clear();
        dataOffset_ = 0;
        if (!data || size < 16) {
            error = "archivio U8 troncato";
            return false;
        }
        if (!(data[0] == 0x55 && data[1] == 0x38 && data[2] == 0x1A && data[3] == 0x01)) {
            error = "magic U8 non valido";
            return false;
        }
        auto be32 = [&](size_t off) -> uint32_t {
            return ((uint32_t)data[off] << 24) | ((uint32_t)data[off + 1] << 16) |
                   ((uint32_t)data[off + 2] << 8) | (uint32_t)data[off + 3];
        };
        const uint32_t nodeTableSize = be32(4);
        const uint32_t totalSize = be32(8);
        dataOffset_ = be32(12);
        if (nodeTableSize == 0 || nodeTableSize % 12 != 0 ||
            (uint64_t)16 + nodeTableSize > size || dataOffset_ > size ||
            (totalSize != 0 && totalSize > size)) {
            error = "tabella nodi U8 non valida";
            return false;
        }
        buffer.assign(data, data + size);
        const uint32_t numNodes = nodeTableSize / 12;
        const size_t stringTable = 16 + nodeTableSize;

        struct DirCtx { std::string path; uint32_t end; };
        std::vector<DirCtx> stack;
        stack.push_back({"", numNodes});
        for (uint32_t i = 0; i < numNodes; ++i) {
            while (stack.size() > 1 && i >= stack.back().end) stack.pop_back();
            const uint8_t* node = data + 16 + (size_t)i * 12;
            uint32_t typeName = be32(16 + (size_t)i * 12);
            uint32_t nameOff = typeName & 0xFFFFFFu;
            bool isDir = (typeName >> 24) != 0;
            uint32_t nextOrSize = be32(16 + (size_t)i * 12 + 4);
            uint32_t parentOrData = be32(16 + (size_t)i * 12 + 8);
            (void)node;
            std::string name;
            size_t namePos = stringTable + nameOff;
            if (namePos < size) {
                size_t maxLen = size - namePos;
                size_t len = 0;
                while (len < maxLen && data[namePos + len] != 0) ++len;
                name.assign((const char*)data + namePos, len);
            }
            if (i == 0) continue; // root
            std::string full = stack.back().path.empty() ? name : stack.back().path + "/" + name;
            Entry e;
            e.path = full;
            e.isDir = isDir;
            if (isDir) {
                e.size = nextOrSize;
                entries.push_back(e);
                stack.push_back({full, nextOrSize});
            } else {
                e.size = nextOrSize;
                e.dataOffset = dataOffset_ + parentOrData;
                if ((uint64_t)e.dataOffset + e.size > size) {
                    error = "file U8 fuori dal buffer: " + full;
                    return false;
                }
                entries.push_back(e);
            }
        }
        return true;
    }

    bool ReadFile(const std::string& path, std::vector<uint8_t>& out) const {
        std::string want = path;
        if (!want.empty() && want[0] == '/') want.erase(want.begin());
        for (const Entry& e : entries) {
            if (!e.isDir && e.path == want) {
                out.assign(buffer.begin() + e.dataOffset, buffer.begin() + e.dataOffset + e.size);
                return true;
            }
        }
        return false;
    }

private:
    std::vector<uint8_t> buffer;
    uint32_t dataOffset_ = 0;
};

} // namespace WiiPort
