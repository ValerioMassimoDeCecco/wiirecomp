#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace WiiPort {

inline uint32_t TplBe32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
inline uint16_t TplBe16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

// -----------------------------------------------------------------------------
// TPL texture archive (.tpl): header {magic 0x0020AF30, numTextures,
// headerSize, descriptor table at +12 of {imageHeaderOffset, paletteOffset}
// pairs}. Image header (0x24 bytes): height/width u16, format u32, data
// offset u32, wrapS/wrapT/minFilter/magFilter u32, lodBias f32, edgeLOD/
// minLOD/maxLOD/unpacked u8. Palette header (0x0C): nitems u16, unpacked u8,
// pad u8, format u32, data offset u32. Offsets are absolute file offsets.
// -----------------------------------------------------------------------------
struct TplTexture {
    uint32_t format = 0;
    uint32_t dataOffset = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint32_t wrapS = 0, wrapT = 0, minFilter = 0, magFilter = 0;
    float lodBias = 0.0f;
    uint8_t edgeLOD = 0, minLOD = 0, maxLOD = 0, unpacked = 0;
    uint32_t imageSize = 0;
    bool hasPalette = false;
    uint16_t paletteItems = 0;
    uint32_t paletteFormat = 0;
    uint32_t paletteDataOffset = 0;
    uint32_t paletteSize = 0;
};

class TplFile {
public:
    std::vector<TplTexture> textures;
    std::string error;

    static uint32_t ComputeTextureSize(uint32_t width, uint32_t height, uint32_t fmt) {
        switch (fmt) {
            case 0: case 8: case 14: // I4, CI4, CMPR
                return ((width + 7) >> 3) * ((height + 7) >> 3) * 32;
            case 1: case 2: case 9: // I8, IA4, CI8
                return ((width + 7) >> 3) * ((height + 7) >> 2) * 32;
            case 3: case 10: case 4: case 5: // IA8, CI14X2, RGB565, RGB5A3
                return ((width + 3) >> 2) * ((height + 3) >> 2) * 32;
            case 6: // RGBA8
                return ((width + 3) >> 2) * ((height + 3) >> 2) * 32 * 2;
            default:
                return 0;
        }
    }

    bool Open(const uint8_t* data, size_t size) {
        textures.clear();
        error.clear();
        if (!data || size < 12) {
            error = "TPL troncato";
            return false;
        }
        if (TplBe32(data) != 0x0020AF30u) {
            error = "magic TPL non valido";
            return false;
        }
        uint32_t num = TplBe32(data + 4);
        if (num > 4096 || (uint64_t)12 + (uint64_t)num * 8 > size) {
            error = "tabella descrittori TPL non valida";
            return false;
        }
        for (uint32_t i = 0; i < num; ++i) {
            const uint8_t* ent = data + 12 + (size_t)i * 8;
            uint32_t imgOff = TplBe32(ent + 0);
            uint32_t palOff = TplBe32(ent + 4);
            if (imgOff == 0 || (uint64_t)imgOff + 0x24 > size) {
                error = "image header TPL fuori dal file";
                return false;
            }
            const uint8_t* h = data + imgOff;
            TplTexture t;
            t.height = TplBe16(h + 0);
            t.width = TplBe16(h + 2);
            t.format = TplBe32(h + 4);
            t.dataOffset = TplBe32(h + 8);
            t.wrapS = TplBe32(h + 12);
            t.wrapT = TplBe32(h + 16);
            t.minFilter = TplBe32(h + 20);
            t.magFilter = TplBe32(h + 24);
            uint32_t biasBits = TplBe32(h + 28);
            std::memcpy(&t.lodBias, &biasBits, 4);
            t.edgeLOD = h[32];
            t.minLOD = h[33];
            t.maxLOD = h[34];
            t.unpacked = h[35];
            t.imageSize = ComputeTextureSize(t.width, t.height, t.format);
            if (palOff != 0) {
                if ((uint64_t)palOff + 12 > size) {
                    error = "palette header TPL fuori dal file";
                    return false;
                }
                const uint8_t* p = data + palOff;
                t.hasPalette = true;
                t.paletteItems = TplBe16(p + 0);
                t.paletteFormat = TplBe32(p + 4);
                t.paletteDataOffset = TplBe32(p + 8);
                t.paletteSize = (uint32_t)t.paletteItems * (t.paletteFormat == 6 ? 4u : 2u);
            }
            textures.push_back(t);
        }
        return true;
    }
};

// -----------------------------------------------------------------------------
// BRRES container directory: header 0x20 ("BRES", byte-order mark, version,
// file size, header size), then a sequence of chunks with 12-byte headers
// {magic, size, padding u16, data offset u16}. MDAT contains sub-chunks
// (TEX0, ...); BRLYT lives in the LYT0 chunk.
// -----------------------------------------------------------------------------
struct BrresChunk {
    std::string magic;
    uint32_t offset = 0;
    uint32_t size = 0;
    uint32_t dataOffset = 0;
};

class BrresFile {
public:
    std::vector<BrresChunk> chunks;
    uint32_t headerSize = 0;
    uint32_t fileSize = 0;
    std::string error;

    bool Open(const uint8_t* data, size_t size) {
        chunks.clear();
        error.clear();
        if (!data || size < 0x20) {
            error = "BRRES troncato";
            return false;
        }
        if (std::memcmp(data, "BRES", 4) != 0) {
            error = "magic BRRES non valido";
            return false;
        }
        fileSize = TplBe32(data + 8);
        headerSize = TplBe32(data + 12);
        if (headerSize < 0x20 || headerSize > size) {
            error = "header size BRRES non valido";
            return false;
        }
        return Walk(data, size, headerSize, size, chunks);
    }

    const BrresChunk* FindChunk(const std::string& magic) const {
        for (const BrresChunk& c : chunks)
            if (c.magic == magic) return &c;
        return nullptr;
    }

    bool ListMdatSubChunks(const uint8_t* data, size_t size, std::vector<BrresChunk>& out) const {
        out.clear();
        const BrresChunk* mdat = FindChunk("MDAT");
        if (!mdat) return false;
        return Walk(data, size, mdat->dataOffset, mdat->offset + mdat->size, out);
    }

private:
    static bool Walk(const uint8_t* data, size_t size, uint32_t start, uint32_t end, std::vector<BrresChunk>& out) {
        uint32_t off = start;
        uint32_t limit = std::min<uint32_t>(end, (uint32_t)size);
        while (off + 12 <= limit) {
            BrresChunk c;
            c.magic.assign((const char*)data + off, 4);
            c.size = TplBe32(data + off + 4);
            c.offset = off;
            c.dataOffset = off + 12;
            if (c.size < 12 || (uint64_t)off + c.size > limit) return false;
            out.push_back(c);
            off += (c.size + 3u) & ~3u;
        }
        return true;
    }
};

} // namespace WiiPort
