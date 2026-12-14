#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace WiiPort {

inline uint32_t BrBe32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
inline uint16_t BrBe16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
inline float BrBeFloat(const uint8_t* p) {
    uint32_t u = BrBe32(p);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
inline std::string BrMagic(const uint8_t* p) { return std::string((const char*)p, 4); }
// Stringa pool BRRES: lunghezza u32 seguita dai caratteri (senza terminatore garantito).
inline bool BrReadPooledString(const uint8_t* data, size_t size, uint32_t charsAbs, std::string& out) {
    if (charsAbs < 4 || charsAbs >= size) return false;
    uint32_t len = BrBe32(data + charsAbs - 4);
    if ((uint64_t)charsAbs + len > size) return false;
    out.assign((const char*)data + charsAbs, len);
    return true;
}

// -----------------------------------------------------------------------------
// BRRES: header 0x10 ("bres", BOM, versione, fileSize, rootOffset,
// numSections), sezione ROOT con ResourceGroup a due livelli (cartelle ->
// risorse). Le voci dei gruppi hanno offset relativi alla base del gruppo;
// il nome e' una stringa pool length-prefixed. I chunk top-level sono
// allineati a 32 byte.
// -----------------------------------------------------------------------------
struct BrresChunk {
    std::string magic;
    uint32_t offset = 0;
    uint32_t size = 0;
    uint32_t dataOffset = 0; // offset + 16 (header comune)
};
struct BrresResource {
    std::string folder;
    std::string name;
    uint32_t offset = 0;
    std::string magic;
    uint32_t size = 0;
    uint32_t version = 0;
};

class BrresFile {
public:
    std::vector<BrresChunk> chunks;
    std::vector<BrresResource> resources;
    uint16_t version = 0;
    uint16_t rootOffset = 0;
    uint16_t numSections = 0;
    uint32_t fileSize = 0;
    std::string error;

    bool Open(const uint8_t* data, size_t size) {
        chunks.clear();
        resources.clear();
        error.clear();
        if (!data || size < 0x10) {
            error = "BRRES troncato";
            return false;
        }
        std::string magic = BrMagic(data);
        for (char& c : magic) c = (char)std::toupper((unsigned char)c);
        if (magic != "BRES") {
            error = "magic BRRES non valido";
            return false;
        }
        if (BrBe16(data + 4) != 0xFEFF) {
            error = "BOM BRRES non big-endian";
            return false;
        }
        version = BrBe16(data + 6);
        fileSize = BrBe32(data + 8);
        rootOffset = BrBe16(data + 12);
        numSections = BrBe16(data + 14);
        if (rootOffset < 0x10 || rootOffset >= size) {
            error = "root offset BRRES non valido";
            return false;
        }
        if (!WalkChunks(data, size, rootOffset, (uint32_t)size, chunks)) {
            // Il walk lineare e' best-effort: la directory ROOT resta autoritativa.
            chunks.clear();
        }
        ParseRootDirectory(data, size);
        return true;
    }

    const BrresChunk* FindChunk(const std::string& magic) const {
        for (const BrresChunk& c : chunks)
            if (c.magic == magic) return &c;
        return nullptr;
    }

    const BrresResource* FindResource(const std::string& name) const {
        for (const BrresResource& r : resources)
            if (r.name == name) return &r;
        return nullptr;
    }

    bool ListMdatSubChunks(const uint8_t* data, size_t size, std::vector<BrresChunk>& out) const {
        out.clear();
        const BrresChunk* mdat = FindChunk("MDAT");
        if (!mdat) return false;
        return WalkChunks(data, size, mdat->dataOffset, mdat->offset + mdat->size, out);
    }

private:
    struct GroupEntry {
        std::string name;
        uint32_t dataAbs = 0;
    };
    static bool ParseGroup(const uint8_t* data, size_t size, uint32_t groupAbs, std::vector<GroupEntry>& out) {
        out.clear();
        if ((uint64_t)groupAbs + 8 > size) return false;
        uint32_t numEntries = BrBe32(data + groupAbs + 4);
        if (numEntries > 4096) return false;
        // entry[0] e' il sentinel a group+8; le voci reali partono da group+0x18
        for (uint32_t i = 0; i < numEntries; ++i) {
            uint32_t eoff = groupAbs + 0x18 + i * 16u;
            if ((uint64_t)eoff + 16 > size) return false;
            GroupEntry e;
            int32_t nameOff = (int32_t)BrBe32(data + eoff + 8);
            int32_t dataOff = (int32_t)BrBe32(data + eoff + 12);
            if (nameOff == 0) e.name = "";
            else BrReadPooledString(data, size, (uint32_t)((int64_t)groupAbs + nameOff), e.name);
            e.dataAbs = (uint32_t)((int64_t)groupAbs + dataOff);
            out.push_back(e);
        }
        return true;
    }
    void ParseRootDirectory(const uint8_t* data, size_t size) {
        if ((uint64_t)rootOffset + 8 > size) return;
        if (BrMagic(data + rootOffset) != "root") return;
        std::vector<GroupEntry> folders;
        if (!ParseGroup(data, size, rootOffset + 8, folders)) return;
        for (const GroupEntry& folder : folders) {
            std::vector<GroupEntry> entries;
            if (!ParseGroup(data, size, folder.dataAbs, entries)) continue;
            for (const GroupEntry& res : entries) {
                BrresResource r;
                r.folder = folder.name;
                r.name = res.name;
                r.offset = res.dataAbs;
                if ((uint64_t)res.dataAbs + 16 <= size) {
                    r.magic = BrMagic(data + res.dataAbs);
                    r.size = BrBe32(data + res.dataAbs + 4);
                    r.version = BrBe32(data + res.dataAbs + 8);
                }
                resources.push_back(r);
            }
        }
    }
    static bool WalkChunks(const uint8_t* data, size_t size, uint32_t start, uint32_t end, std::vector<BrresChunk>& out) {
        uint32_t off = start;
        uint32_t limit = std::min<uint32_t>(end, (uint32_t)size);
        while (off + 8 <= limit) {
            BrresChunk c;
            c.magic = BrMagic(data + off);
            c.size = BrBe32(data + off + 4);
            c.offset = off;
            c.dataOffset = off + 16;
            if (c.size < 8 || (uint64_t)off + c.size > limit) return false;
            out.push_back(c);
            uint32_t next = (off + c.size + 31u) & ~31u; // i chunk sono allineati a 32 byte assoluti
            if (next <= off) return false;
            off = next;
        }
        return true;
    }
};

// -----------------------------------------------------------------------------
// TEX0 (versione 3 NW4R, piu' le layout legacy v1/v2 di BrawlBox).
// -----------------------------------------------------------------------------
struct Tex0Info {
    uint32_t version = 0;
    uint32_t chunkSize = 0;
    uint32_t headerLen = 0;
    std::string name;
    bool hasPalette = false;
    uint16_t width = 0;
    uint16_t height = 0;
    uint32_t format = 0;
    uint32_t numMipmaps = 0;
    float minLod = 0.0f;
    float maxLod = 0.0f;
    uint32_t dataOffset = 0; // assoluto nel buffer
    uint32_t dataSize = 0;
};

class Tex0File {
public:
    Tex0Info info;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t chunkOff) {
        error.clear();
        if (!data || (uint64_t)chunkOff + 0x40 > size) {
            error = "TEX0 troncato";
            return false;
        }
        if (BrMagic(data + chunkOff) != "TEX0") {
            error = "magic TEX0 non valido";
            return false;
        }
        info = Tex0Info{};
        info.chunkSize = BrBe32(data + chunkOff + 4);
        info.version = BrBe32(data + chunkOff + 8);
        const uint8_t* c = data + chunkOff;
        uint32_t stringOffset = 0;
        if (info.version == 1) {
            info.headerLen = BrBe32(c + 0x10);
            stringOffset = BrBe32(c + 0x14);
            info.hasPalette = BrBe32(c + 0x18) != 0;
            info.width = BrBe16(c + 0x1C);
            info.height = BrBe16(c + 0x1E);
            info.format = BrBe32(c + 0x20);
            info.numMipmaps = BrBe32(c + 0x24);
            info.minLod = BrBeFloat(c + 0x28);
            info.maxLod = BrBeFloat(c + 0x2C);
        } else if (info.version == 2) {
            info.hasPalette = BrBe32(c + 0x10) != 0;
            info.headerLen = BrBe32(c + 0x14);
            stringOffset = BrBe32(c + 0x18);
            info.width = BrBe16(c + 0x20);
            info.height = BrBe16(c + 0x22);
            info.format = BrBe32(c + 0x24);
            info.numMipmaps = BrBe32(c + 0x28);
            info.minLod = BrBeFloat(c + 0x2C);
            info.maxLod = BrBeFloat(c + 0x30);
        } else { // v3 (NW4R standard): headerLen == section0 offset
            info.headerLen = BrBe32(c + 0x10);
            stringOffset = BrBe32(c + 0x14);
            info.hasPalette = BrBe32(c + 0x18) != 0;
            info.width = BrBe16(c + 0x1C);
            info.height = BrBe16(c + 0x1E);
            info.format = BrBe32(c + 0x20);
            info.numMipmaps = BrBe32(c + 0x24);
            info.minLod = BrBeFloat(c + 0x28);
            info.maxLod = BrBeFloat(c + 0x2C);
        }
        if (stringOffset != 0) {
            uint32_t nameAbs = chunkOff + stringOffset;
            if (!BrReadPooledString(data, size, nameAbs, info.name)) {
                // Fallback: C-string diretta all'indirizzo puntato.
                if (nameAbs < size) {
                    size_t maxLen = size - nameAbs;
                    size_t len = 0;
                    while (len < maxLen && data[nameAbs + len] != 0) ++len;
                    info.name.assign((const char*)data + nameAbs, len);
                }
            }
        }
        info.dataOffset = chunkOff + info.headerLen;
        info.dataSize = info.chunkSize >= info.headerLen ? info.chunkSize - info.headerLen : 0;
        if (info.dataOffset > size || (uint64_t)info.dataOffset + info.dataSize > size) {
            error = "dati pixel TEX0 fuori dal buffer";
            return false;
        }
        return true;
    }
};

// -----------------------------------------------------------------------------
// MDL0: header comune + tabella offset sezioni (11/13/14 in base alla
// versione) + string offset del nome + MDL0Props. Ogni sezione puntata e'
// un ResourceGroup BRRES; le voci espongono nome e dati (primo u32 = lunghezza
// per bone/vertex/material/object). Bone e array-section (vertici/normali/
// colori/UV) e materiali/object sono decodificati nei campi principali.
// -----------------------------------------------------------------------------
enum Mdl0Kind : int {
    MDL0_DRAWLISTS = 0, MDL0_BONES, MDL0_POSITIONS, MDL0_NORMALS, MDL0_COLORS, MDL0_UVS,
    MDL0_FURVECTORS, MDL0_FURLAYERS, MDL0_MATERIALS, MDL0_SHADERS, MDL0_OBJECTS,
    MDL0_TEXTURELINKS, MDL0_PALETTELINKS, MDL0_USERDATA, MDL0_KIND_COUNT
};

struct Mdl0Entry {
    std::string name;
    uint32_t dataOffset = 0; // assoluto
    uint32_t dataLength = 0; // primo u32 ai dati (se leggibile)
};
struct Mdl0Bone {
    std::string name;
    uint32_t index = 0, id = 0, flags = 0;
    float scale[3]{}, rotation[3]{}, translation[3]{};
    float bboxMin[3]{}, bboxMax[3]{};
    int32_t parentOff = 0, firstChildOff = 0, nextSiblingOff = 0, prevSiblingOff = 0;
};
struct Mdl0ArraySection {
    std::string name;
    uint32_t index = 0, componentCount = 0, format = 0, divisor = 0, stride = 0, count = 0;
    uint32_t dataOffsetAbs = 0;
};
struct Mdl0Layer {
    uint32_t textureId = 0, paletteId = 0, wrapS = 0, wrapT = 0, minFilter = 0, magFilter = 0;
    float lodBias = 0.0f;
};
struct Mdl0Material {
    std::string name;
    uint32_t index = 0, flags = 0;
    uint8_t texgens = 0, lightChannels = 0, tevStages = 0, indirectTextures = 0;
    uint32_t numTextures = 0;
    std::vector<Mdl0Layer> layers;
};
struct Mdl0Object {
    std::string name;
    int32_t boneIndex = 0;
    uint32_t vertexDeclSize = 0, vertexDeclOffset = 0, vertexDataSize = 0, vertexDataOffset = 0;
    uint32_t vertexCount = 0, faceCount = 0;
    uint16_t vertexGroup = 0, normalGroup = 0, colorGroups[2]{};
    uint16_t texCoordGroups[8]{};
};
struct Mdl0Section {
    int kind = 0;
    std::vector<Mdl0Entry> entries;
};

class Mdl0File {
public:
    uint32_t version = 0;
    uint32_t chunkSize = 0;
    std::string name;
    int32_t numVertices = 0, numFaces = 0, numNodes = 0;
    uint32_t scalingRule = 0, texMatrixMode = 0;
    uint8_t needNrmMtx = 0, needTexMtx = 0, enableExtents = 0, envMtxMode = 0;
    int32_t boneTableOffset = 0;
    float extentsMin[3]{}, extentsMax[3]{};
    std::vector<Mdl0Section> sections;
    std::vector<Mdl0Bone> bones;
    std::vector<Mdl0ArraySection> positions, normals, colors, uvs;
    std::vector<Mdl0Material> materials;
    std::vector<Mdl0Object> objects;
    std::string error;

    static int FileIndexForKind(int kind, uint32_t version) {
        if (kind < 6) return kind;
        if (kind == 6 || kind == 7) return version >= 10 ? kind : -1;
        return version >= 10 ? kind : kind - 2;
    }

    bool ParseAt(const uint8_t* data, size_t size, uint32_t chunkOff) {
        error.clear();
        sections.clear(); bones.clear(); positions.clear(); normals.clear();
        colors.clear(); uvs.clear(); materials.clear(); objects.clear(); name.clear();
        if (!data || (uint64_t)chunkOff + 0x10 > size) {
            error = "MDL0 troncato";
            return false;
        }
        if (BrMagic(data + chunkOff) != "MDL0") {
            error = "magic MDL0 non valido";
            return false;
        }
        chunkSize = BrBe32(data + chunkOff + 4);
        version = BrBe32(data + chunkOff + 8);
        const int numSections = version >= 11 ? 14 : (version >= 10 ? 13 : 11);
        const uint32_t propsOff = chunkOff + 0x10 + (uint32_t)numSections * 4 + 4;
        if ((uint64_t)propsOff + 0x40 > size || chunkOff + chunkSize > size) {
            error = "header MDL0 fuori dal buffer";
            return false;
        }
        const uint8_t* c = data + chunkOff;
        uint32_t stringOffset = BrBe32(c + 0x10 + (uint32_t)numSections * 4);
        if (stringOffset != 0)
            BrReadPooledString(data, size, chunkOff + stringOffset, name);

        const uint8_t* p = data + propsOff;
        // lenProps@0, ofsMdl0@4, scaling@8, texMatrixMode@0xC, numVerts@0x10,
        // numFaces@0x14, origPath@0x18, numNodes@0x1C, flags@0x20..0x23,
        // boneTableOffset@0x24, extents@0x28/@0x34
        scalingRule = BrBe32(p + 8);
        texMatrixMode = BrBe32(p + 12);
        numVertices = (int32_t)BrBe32(p + 16);
        numFaces = (int32_t)BrBe32(p + 20);
        numNodes = (int32_t)BrBe32(p + 28);
        needNrmMtx = p[32]; needTexMtx = p[33]; enableExtents = p[34]; envMtxMode = p[35];
        boneTableOffset = (int32_t)BrBe32(p + 36);
        for (int i = 0; i < 3; ++i) {
            extentsMin[i] = BrBeFloat(p + 40 + i * 4);
            extentsMax[i] = BrBeFloat(p + 52 + i * 4);
        }

        for (int kind = 0; kind < MDL0_KIND_COUNT; ++kind) {
            int fidx = FileIndexForKind(kind, version);
            if (fidx < 0) continue;
            int32_t secOff = (int32_t)BrBe32(c + 0x10 + (uint32_t)fidx * 4);
            if (secOff == 0) continue;
            uint32_t groupAbs = chunkOff + (uint32_t)secOff;
            Mdl0Section sec;
            sec.kind = kind;
            if (!ParseGroupEntries(data, size, groupAbs, sec.entries)) continue;
            sections.push_back(sec);
            DecodeSection(static_cast<Mdl0Kind>(kind), data, size, sec.entries);
        }
        return true;
    }

private:
    bool ParseGroupEntries(const uint8_t* data, size_t size, uint32_t groupAbs, std::vector<Mdl0Entry>& out) const {
        if ((uint64_t)groupAbs + 8 > size) return false;
        uint32_t numEntries = BrBe32(data + groupAbs + 4);
        if (numEntries > 4096) return false;
        for (uint32_t i = 0; i < numEntries; ++i) {
            uint32_t eoff = groupAbs + 0x18 + i * 16u;
            if ((uint64_t)eoff + 16 > size) return false;
            Mdl0Entry e;
            int32_t nameOff = (int32_t)BrBe32(data + eoff + 8);
            int32_t dataOff = (int32_t)BrBe32(data + eoff + 12);
            if (nameOff != 0) BrReadPooledString(data, size, (uint32_t)((int64_t)groupAbs + nameOff), e.name);
            e.dataOffset = (uint32_t)((int64_t)groupAbs + dataOff);
            if ((uint64_t)e.dataOffset + 4 <= size) e.dataLength = BrBe32(data + e.dataOffset);
            out.push_back(e);
        }
        return true;
    }

    void DecodeSection(Mdl0Kind kind, const uint8_t* data, size_t size, const std::vector<Mdl0Entry>& entries) {
        for (const Mdl0Entry& e : entries) {
            const uint8_t* d = (e.dataOffset < size) ? data + e.dataOffset : nullptr;
            size_t avail = d ? size - e.dataOffset : 0;
            switch (kind) {
                case MDL0_BONES: {
                    if (!d || avail < 0x70) break;
                    Mdl0Bone b;
                    b.name = e.name;
                    b.index = BrBe32(d + 0x0C);
                    b.id = BrBe32(d + 0x10);
                    b.flags = BrBe32(d + 0x14);
                    for (int i = 0; i < 3; ++i) {
                        b.scale[i] = BrBeFloat(d + 0x20 + i * 4);
                        b.rotation[i] = BrBeFloat(d + 0x2C + i * 4);
                        b.translation[i] = BrBeFloat(d + 0x38 + i * 4);
                        b.bboxMin[i] = BrBeFloat(d + 0x44 + i * 4);
                        b.bboxMax[i] = BrBeFloat(d + 0x50 + i * 4);
                    }
                    b.parentOff = (int32_t)BrBe32(d + 0x5C);
                    b.firstChildOff = (int32_t)BrBe32(d + 0x60);
                    b.nextSiblingOff = (int32_t)BrBe32(d + 0x64);
                    b.prevSiblingOff = (int32_t)BrBe32(d + 0x68);
                    bones.push_back(b);
                    break;
                }
                case MDL0_POSITIONS: case MDL0_NORMALS: case MDL0_COLORS: case MDL0_UVS: {
                    if (!d || avail < 0x20) break;
                    Mdl0ArraySection a;
                    a.name = e.name;
                    int32_t dataOff = (int32_t)BrBe32(d + 8);
                    a.index = BrBe32(d + 0x10);
                    a.componentCount = BrBe32(d + 0x14);
                    a.format = BrBe32(d + 0x18);
                    a.divisor = d[0x1C];
                    a.stride = d[0x1D];
                    a.count = BrBe16(d + 0x1E);
                    a.dataOffsetAbs = e.dataOffset + (uint32_t)std::max<int32_t>(dataOff, 0);
                    if (kind == MDL0_POSITIONS) positions.push_back(a);
                    else if (kind == MDL0_NORMALS) normals.push_back(a);
                    else if (kind == MDL0_COLORS) colors.push_back(a);
                    else uvs.push_back(a);
                    break;
                }
                case MDL0_MATERIALS: {
                    if (!d || avail < 0x34) break;
                    Mdl0Material m;
                    m.name = e.name;
                    m.index = BrBe32(d + 0x0C);
                    m.flags = BrBe32(d + 0x10);
                    m.texgens = d[0x14];
                    m.lightChannels = d[0x15];
                    m.tevStages = d[0x16];
                    m.indirectTextures = d[0x17];
                    m.numTextures = BrBe32(d + 0x2C);
                    int32_t layerOff = (int32_t)BrBe32(d + 0x30);
                    if (layerOff > 0 && m.numTextures > 0 && m.numTextures <= 8) {
                        size_t base = e.dataOffset + (size_t)layerOff;
                        for (uint32_t li = 0; li < m.numTextures; ++li) {
                            size_t lo = base + li * 0x34;
                            if (lo + 0x30 > size) break;
                            Mdl0Layer layer;
                            layer.textureId = BrBe32(data + lo + 0x10);
                            layer.paletteId = BrBe32(data + lo + 0x14);
                            layer.wrapS = BrBe32(data + lo + 0x18);
                            layer.wrapT = BrBe32(data + lo + 0x1C);
                            layer.minFilter = BrBe32(data + lo + 0x20);
                            layer.magFilter = BrBe32(data + lo + 0x24);
                            layer.lodBias = BrBeFloat(data + lo + 0x28);
                            m.layers.push_back(layer);
                        }
                    }
                    materials.push_back(m);
                    break;
                }
                case MDL0_OBJECTS: {
                    if (!d || avail < 0x68) break;
                    Mdl0Object o;
                    o.name = e.name;
                    o.boneIndex = (int32_t)BrBe32(d + 0x08);
                    o.vertexDeclSize = BrBe32(d + 0x18);
                    o.vertexDeclOffset = BrBe32(d + 0x20);
                    o.vertexDataSize = BrBe32(d + 0x24);
                    o.vertexDataOffset = BrBe32(d + 0x28);
                    o.vertexCount = BrBe32(d + 0x40);
                    o.faceCount = BrBe32(d + 0x44);
                    o.vertexGroup = BrBe16(d + 0x48);
                    o.normalGroup = BrBe16(d + 0x4A);
                    o.colorGroups[0] = BrBe16(d + 0x4C);
                    o.colorGroups[1] = BrBe16(d + 0x4E);
                    for (int i = 0; i < 8; ++i) o.texCoordGroups[i] = BrBe16(d + 0x50 + i * 2);
                    objects.push_back(o);
                    break;
                }
                default: break;
            }
        }
    }
};

// -----------------------------------------------------------------------------
// BRLYT (standalone .brlyt / layout NW4R): sezioni lyt1/txl1/fnl1/mat1 e
// albero di pane con pas1/pae1 (gerarchia) e grp1/grs1/gre1 (gruppi).
// -----------------------------------------------------------------------------
struct BrlytPane {
    std::string type; // pan1/pic1/bnd1/txt1/wnd1
    std::string name;
    int parent = -1;
    uint8_t flags = 0, origin = 0, alpha = 0;
    float translate[3]{}, rotate[3]{}, scale[2]{1, 1}, width = 0, height = 0;
    uint16_t materialId = 0xFFFF;
    bool hasMaterial = false;
};
struct BrlytGroup {
    std::string name;
    std::vector<std::string> paneNames;
};

class BrlytFile {
public:
    float layoutWidth = 0, layoutHeight = 0;
    bool layoutCentered = false;
    std::vector<std::string> textures, fonts, materialNames;
    std::vector<BrlytPane> panes;
    std::vector<BrlytGroup> groups;
    std::string error;

    bool Open(const uint8_t* data, size_t size) {
        textures.clear(); fonts.clear(); materialNames.clear(); panes.clear(); groups.clear();
        error.clear();
        if (!data || size < 0x10 || BrMagic(data) != "RLYT") {
            error = "magic BRLYT non valido";
            return false;
        }
        uint16_t numSections = BrBe16(data + 14);
        uint32_t off = BrBe16(data + 12);
        std::vector<int32_t> paneStack;
        for (uint16_t s = 0; s < numSections; ++s) {
            if ((uint64_t)off + 8 > size) { error = "sezione BRLYT fuori"; return false; }
            std::string magic = BrMagic(data + off);
            uint32_t secSize = BrBe32(data + off + 4);
            if (secSize < 8 || (uint64_t)off + secSize > size) {
                error = "dimensione sezione BRLYT non valida";
                return false;
            }
            const uint8_t* sec = data + off;
            if (magic == "lyt1" && secSize >= 20) {
                layoutCentered = sec[8] != 0;
                layoutWidth = BrBeFloat(sec + 0x0C);
                layoutHeight = BrBeFloat(sec + 0x10);
            } else if (magic == "txl1" || magic == "fnl1") {
                ParseStringList(sec, secSize, magic == "txl1" ? textures : fonts);
            } else if (magic == "mat1") {
                ParseMaterials(sec, secSize);
            } else if (magic == "pas1") {
                paneStack.push_back(panes.empty() ? -1 : (int32_t)panes.size() - 1);
            } else if (magic == "pae1") {
                if (!paneStack.empty()) paneStack.pop_back();
            } else if (magic == "grp1") {
                ParseGroup(sec, secSize);
            } else if (magic == "pan1" || magic == "bnd1" || magic == "pic1" || magic == "txt1" || magic == "wnd1") {
                ParsePane(sec, secSize, magic, (int32_t)panes.size(), paneStack);
            }
            off += (secSize + 3u) & ~3u;
        }
        return true;
    }

private:
    void ParseStringList(const uint8_t* sec, uint32_t secSize, std::vector<std::string>& out) {
        if (secSize < 12) return;
        uint16_t n = BrBe16(sec + 8);
        for (uint16_t i = 0; i < n; ++i) {
            size_t entOff = 12 + (size_t)i * 8;
            if (entOff + 4 > secSize) break;
            uint32_t ofs = BrBe32(sec + entOff);
            size_t spos = 12 + ofs;
            if (spos >= secSize) { out.push_back(""); continue; }
            size_t maxLen = secSize - spos;
            size_t len = 0;
            while (len < maxLen && sec[spos + len] != 0) ++len;
            out.emplace_back((const char*)sec + spos, len);
        }
    }
    void ParseMaterials(const uint8_t* sec, uint32_t secSize) {
        if (secSize < 12) return;
        uint16_t n = BrBe16(sec + 8);
        for (uint16_t i = 0; i < n; ++i) {
            size_t entOff = 12 + (size_t)i * 4;
            if (entOff + 4 > secSize) break;
            uint32_t moffs = BrBe32(sec + entOff);
            if (moffs + 20 > secSize) { materialNames.push_back(""); continue; }
            std::string name((const char*)sec + moffs, 20);
            size_t z = name.find('\0');
            if (z != std::string::npos) name.resize(z);
            materialNames.push_back(name);
        }
    }
    void ParseGroup(const uint8_t* sec, uint32_t secSize) {
        if (secSize < 0x1C) return;
        BrlytGroup g;
        std::string name((const char*)sec + 8, 16);
        size_t z = name.find('\0');
        g.name = (z == std::string::npos) ? name : name.substr(0, z);
        uint16_t n = BrBe16(sec + 0x18);
        for (uint16_t i = 0; i < n; ++i) {
            size_t off = 0x1C + (size_t)i * 16;
            if (off + 16 > secSize) break;
            std::string pn((const char*)sec + off, 16);
            size_t pz = pn.find('\0');
            g.paneNames.push_back(pz == std::string::npos ? pn : pn.substr(0, pz));
        }
        groups.push_back(g);
    }
    void ParsePane(const uint8_t* sec, uint32_t secSize, const std::string& type, int32_t selfIndex,
                   const std::vector<int32_t>& stack) {
        if (secSize < 8 + 0x44) return;
        const uint8_t* p = sec + 8;
        BrlytPane pane;
        pane.type = type;
        pane.flags = p[0];
        pane.origin = p[1];
        pane.alpha = p[2];
        std::string name((const char*)p + 4, 16);
        size_t z = name.find('\0');
        pane.name = (z == std::string::npos) ? name : name.substr(0, z);
        for (int i = 0; i < 3; ++i) {
            pane.translate[i] = BrBeFloat(p + 0x1C + i * 4);
            pane.rotate[i] = BrBeFloat(p + 0x28 + i * 4);
        }
        pane.scale[0] = BrBeFloat(p + 0x34);
        pane.scale[1] = BrBeFloat(p + 0x38);
        pane.width = BrBeFloat(p + 0x3C);
        pane.height = BrBeFloat(p + 0x40);
        if (!stack.empty()) pane.parent = stack.back();
        if (type == "pic1" && secSize >= 0x60) {
            pane.materialId = BrBe16(sec + 0x5C);
            pane.hasMaterial = true;
        } else if (type == "txt1" && secSize >= 0x54) {
            pane.materialId = BrBe16(sec + 0x50);
            pane.hasMaterial = true;
        }
        panes.push_back(pane);
        (void)selfIndex;
    }
};

} // namespace WiiPort
