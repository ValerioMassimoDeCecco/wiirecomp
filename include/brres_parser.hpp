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
struct BrlytTextureMap {
    uint16_t textureId = 0;
    uint8_t wrapS = 0, wrapT = 0, minFilter = 0, magFilter = 0;
};
struct BrlytSRT {
    float tx = 0, ty = 0, rotation = 0, sx = 1, sy = 1;
};
struct BrlytTexGen {
    uint8_t type = 0, source = 0, matrixSource = 0;
};
struct BrlytIndirectStage {
    uint8_t texCoordId = 0, textureId = 0, scaleS = 0, scaleT = 0;
};
struct BrlytMaterial {
    std::string name;
    int16_t foreColor[4]{}, backColor[4]{}, colorReg3[4]{};
    uint8_t tevColor[4][4]{};
    uint32_t flags = 0;
    std::vector<BrlytTextureMap> textureMaps;
    std::vector<BrlytSRT> textureSRTs;
    std::vector<BrlytTexGen> texCoordGens;
    bool hasChannelControl = false;
    uint8_t chanColorSrc = 0, chanAlphaSrc = 0;
    bool hasMaterialColor = false;
    uint8_t materialColor[4]{};
    bool hasSwapTable = false;
    uint8_t swapTable[4]{};
    std::vector<BrlytSRT> indirectSRTs;
    std::vector<BrlytIndirectStage> indirectStages;
    std::vector<std::array<uint8_t, 16>> tevStages;
    bool hasAlphaCompare = false;
    uint8_t alphaCond0 = 0, alphaCond1 = 0, alphaOp = 0, alphaVal0 = 0, alphaVal1 = 0;
    bool hasBlendMode = false;
    uint8_t blend[4]{};
};

class BrlytFile {
public:
    float layoutWidth = 0, layoutHeight = 0;
    bool layoutCentered = false;
    std::vector<std::string> textures, fonts, materialNames;
    std::vector<BrlytMaterial> materials;
    std::vector<BrlytPane> panes;
    std::vector<BrlytGroup> groups;
    std::string error;

    bool Open(const uint8_t* data, size_t size) {
        textures.clear(); fonts.clear(); materialNames.clear(); materials.clear(); panes.clear(); groups.clear();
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
            BrlytMaterial mat;
            if (moffs + 20 > secSize) {
                materialNames.push_back("");
                materials.push_back(mat);
                continue;
            }
            std::string name((const char*)sec + moffs, 20);
            size_t z = name.find('\0');
            if (z != std::string::npos) name.resize(z);
            mat.name = name;
            materialNames.push_back(name);
            const uint8_t* m = sec + moffs;
            uint32_t avail = secSize - moffs;
            auto need = [&](uint32_t off, uint32_t len) { return (uint64_t)off + len <= avail; };
            if (!need(0, 0x40)) { materials.push_back(mat); continue; }
            for (int c = 0; c < 4; ++c) {
                mat.foreColor[c] = (int16_t)BrBe16(m + 0x14 + c * 2);
                mat.backColor[c] = (int16_t)BrBe16(m + 0x1C + c * 2);
                mat.colorReg3[c] = (int16_t)BrBe16(m + 0x24 + c * 2);
            }
            for (int c = 0; c < 4; ++c)
                for (int b = 0; b < 4; ++b) mat.tevColor[c][b] = m[0x2C + c * 4 + b];
            mat.flags = BrBe32(m + 0x3C);
            const uint32_t flags = mat.flags;
            uint32_t cur = 0x40;
            auto readSRT = [&](BrlytSRT& s) {
                if (!need(cur, 20)) return;
                s.tx = BrBeFloat(m + cur); s.ty = BrBeFloat(m + cur + 4);
                s.rotation = BrBeFloat(m + cur + 8);
                s.sx = BrBeFloat(m + cur + 12); s.sy = BrBeFloat(m + cur + 16);
                cur += 20;
            };
            const uint32_t nTexMaps = flags & 0xFu;
            for (uint32_t k = 0; k < nTexMaps; ++k) {
                if (!need(cur, 4)) break;
                BrlytTextureMap tm;
                tm.textureId = BrBe16(m + cur);
                uint16_t setting = BrBe16(m + cur + 2);
                tm.wrapS = (uint8_t)((setting >> 8) & 3u);
                tm.wrapT = (uint8_t)(setting & 3u);
                tm.minFilter = (uint8_t)((setting >> 10) & 7u);
                tm.magFilter = (uint8_t)((setting >> 2) & 3u);
                mat.textureMaps.push_back(tm);
                cur += 4;
            }
            const uint32_t nSRTs = (flags >> 4) & 0xFu;
            for (uint32_t k = 0; k < nSRTs; ++k) { BrlytSRT s; readSRT(s); mat.textureSRTs.push_back(s); }
            const uint32_t nTexGens = (flags >> 8) & 0xFu;
            for (uint32_t k = 0; k < nTexGens; ++k) {
                if (!need(cur, 4)) break;
                mat.texCoordGens.push_back({m[cur], m[cur + 1], m[cur + 2]});
                cur += 4;
            }
            mat.hasChannelControl = ((flags >> 25) & 1u) != 0;
            if (mat.hasChannelControl && need(cur, 4)) {
                mat.chanColorSrc = m[cur];
                mat.chanAlphaSrc = m[cur + 1];
                cur += 4;
            }
            mat.hasMaterialColor = ((flags >> 27) & 1u) != 0;
            if (mat.hasMaterialColor && need(cur, 4)) {
                std::memcpy(mat.materialColor, m + cur, 4);
                cur += 4;
            }
            mat.hasSwapTable = ((flags >> 12) & 1u) != 0;
            if (mat.hasSwapTable && need(cur, 4)) {
                std::memcpy(mat.swapTable, m + cur, 4);
                cur += 4;
            }
            const uint32_t nIndSRTs = (flags >> 13) & 3u;
            for (uint32_t k = 0; k < nIndSRTs; ++k) { BrlytSRT s; readSRT(s); mat.indirectSRTs.push_back(s); }
            const uint32_t nIndStages = (flags >> 15) & 7u;
            for (uint32_t k = 0; k < nIndStages; ++k) {
                if (!need(cur, 4)) break;
                mat.indirectStages.push_back({m[cur], m[cur + 1], m[cur + 2], m[cur + 3]});
                cur += 4;
            }
            const uint32_t nTev = (flags >> 18) & 0x1Fu;
            for (uint32_t k = 0; k < nTev; ++k) {
                if (!need(cur, 16)) break;
                std::array<uint8_t, 16> stage{};
                std::memcpy(stage.data(), m + cur, 16);
                mat.tevStages.push_back(stage);
                cur += 16;
            }
            mat.hasAlphaCompare = ((flags >> 23) & 1u) != 0;
            if (mat.hasAlphaCompare && need(cur, 4)) {
                uint8_t conds = m[cur];
                mat.alphaCond0 = (uint8_t)(conds & 0xFu);
                mat.alphaCond1 = (uint8_t)((conds >> 4) & 0xFu);
                mat.alphaOp = m[cur + 1];
                mat.alphaVal0 = m[cur + 2];
                mat.alphaVal1 = m[cur + 3];
                cur += 4;
            }
            mat.hasBlendMode = ((flags >> 24) & 1u) != 0;
            if (mat.hasBlendMode && need(cur, 4)) {
                std::memcpy(mat.blend, m + cur, 4);
                cur += 4;
            }
            materials.push_back(mat);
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

// =============================================================================
// Chunk di animazione NW4R (CHR0/CLR0/PAT0/SRT0/SHP0/VIS0/SCN0).
// Tutti condividono l'header comune BRRES (magic, size, version, bresOffset)
// seguito da campi specifici della versione e da un ResourceGroup di entry
// nominate. Le tracce CHR0/SRT0 usano i sei formati NW4R (I4/I6/I12/L1/L2/L4).
// =============================================================================
struct AnimGroupEntry {
    std::string name;
    uint32_t dataAbs = 0;
};
inline bool BrParseAnimGroup(const uint8_t* data, size_t size, uint32_t groupAbs, std::vector<AnimGroupEntry>& out) {
    out.clear();
    if ((uint64_t)groupAbs + 8 > size) return false;
    uint32_t numEntries = BrBe32(data + groupAbs + 4);
    if (numEntries > 4096) return false;
    for (uint32_t i = 0; i < numEntries; ++i) {
        uint32_t eoff = groupAbs + 0x18 + i * 16u;
        if ((uint64_t)eoff + 16 > size) return false;
        AnimGroupEntry e;
        int32_t nameOff = (int32_t)BrBe32(data + eoff + 8);
        int32_t dataOff = (int32_t)BrBe32(data + eoff + 12);
        if (nameOff != 0) BrReadPooledString(data, size, (uint32_t)((int64_t)groupAbs + nameOff), e.name);
        e.dataAbs = (uint32_t)((int64_t)groupAbs + dataOff);
        out.push_back(e);
    }
    return true;
}
inline std::string BrReadNameField(const uint8_t* data, size_t size, uint32_t charsAbs) {
    std::string s;
    if (BrReadPooledString(data, size, charsAbs, s)) return s;
    if (charsAbs < size) {
        size_t maxLen = size - charsAbs;
        size_t len = 0;
        while (len < maxLen && data[charsAbs + len] != 0) ++len;
        s.assign((const char*)data + charsAbs, len);
    }
    return s;
}
struct AnimTrackData {
    int format = 0;
    float frameScale = 0.0f, step = 0.0f, base = 0.0f;
    std::vector<float> keyFrames;
    std::vector<float> keyValues;
};
inline bool BrParseAnimTrack(const uint8_t* data, size_t size, uint32_t abs, int format,
                             uint32_t frameLimit, bool shortI6, AnimTrackData& out) {
    out = AnimTrackData{};
    out.format = format;
    auto need = [&](uint32_t n) { return (uint64_t)abs + n <= size; };
    switch (format) {
        case 1: { // I4
            if (!need(16)) return false;
            uint16_t numKeys = BrBe16(data + abs);
            out.frameScale = BrBeFloat(data + abs + 4);
            out.step = BrBeFloat(data + abs + 8);
            out.base = BrBeFloat(data + abs + 12);
            for (uint32_t i = 0; i < numKeys; ++i) {
                uint32_t ko = abs + 16 + i * 4;
                if (!need(ko - abs + 4)) return false;
                uint32_t raw = BrBe32(data + ko);
                out.keyFrames.push_back((float)(raw >> 24));
                out.keyValues.push_back(out.base + (float)((raw >> 12) & 0xFFFu) * out.step);
            }
            return true;
        }
        case 2: { // I6
            uint32_t hdr = shortI6 ? 8 : 16;
            if (!need(hdr)) return false;
            uint16_t numKeys = BrBe16(data + abs);
            out.frameScale = BrBeFloat(data + abs + 4);
            if (shortI6) { out.step = 1.0f / 256.0f; out.base = 0.0f; }
            else {
                out.step = BrBeFloat(data + abs + 8);
                out.base = BrBeFloat(data + abs + 12);
            }
            for (uint32_t i = 0; i < numKeys; ++i) {
                uint32_t ko = abs + hdr + i * 6;
                if (!need(ko - abs + 6)) return false;
                uint32_t frameIdx = (uint32_t)BrBe16(data + ko) >> 5;
                uint32_t quant = BrBe16(data + ko + 2);
                out.keyFrames.push_back((float)frameIdx);
                out.keyValues.push_back(out.base + (float)quant * out.step);
            }
            return true;
        }
        case 3: { // I12
            if (!need(8)) return false;
            uint16_t numKeys = BrBe16(data + abs);
            out.frameScale = BrBeFloat(data + abs + 4);
            for (uint32_t i = 0; i < numKeys; ++i) {
                uint32_t ko = abs + 8 + i * 12;
                if (!need(ko - abs + 12)) return false;
                out.keyFrames.push_back(BrBeFloat(data + ko));
                out.keyValues.push_back(BrBeFloat(data + ko + 4));
            }
            return true;
        }
        case 4: { // L1
            if (!need(8)) return false;
            out.step = BrBeFloat(data + abs);
            out.base = BrBeFloat(data + abs + 4);
            for (uint32_t i = 0; i < frameLimit; ++i) {
                if (!need(8 + i)) return false;
                out.keyFrames.push_back((float)i);
                out.keyValues.push_back(out.base + (float)data[abs + 8 + i] * out.step);
            }
            return true;
        }
        case 5: { // L2
            if (!need(8)) return false;
            out.step = BrBeFloat(data + abs);
            out.base = BrBeFloat(data + abs + 4);
            for (uint32_t i = 0; i < frameLimit; ++i) {
                if (!need(8 + i * 2 + 2)) return false;
                out.keyFrames.push_back((float)i);
                out.keyValues.push_back(out.base + (float)BrBe16(data + abs + 8 + i * 2) * out.step);
            }
            return true;
        }
        case 6: { // L4
            for (uint32_t i = 0; i < frameLimit; ++i) {
                if (!need(i * 4 + 4)) return false;
                out.keyFrames.push_back((float)i);
                out.keyValues.push_back(BrBeFloat(data + abs + i * 4));
            }
            return true;
        }
        default:
            return true; // formato None: nessuna traccia
    }
}

struct AnimCommon {
    uint32_t size = 0, version = 0;
    int32_t bresOffset = 0;
};
inline bool BrParseAnimCommon(const uint8_t* data, size_t size, uint32_t off, const char* magic, AnimCommon& out) {
    if (!data || (uint64_t)off + 16 > size) return false;
    if (std::memcmp(data + off, magic, 4) != 0) return false;
    out.size = BrBe32(data + off + 4);
    out.version = BrBe32(data + off + 8);
    out.bresOffset = (int32_t)BrBe32(data + off + 12);
    return out.size >= 16 && (uint64_t)off + out.size <= size;
}

// ---------------- CHR0 ----------------
struct Chr0Channel {
    bool present = false, isFixed = false;
    float fixedValue = 0.0f;
    AnimTrackData track;
};
struct Chr0BoneAnim {
    std::string name;
    uint32_t code = 0;
    bool groupExists[3]{};
    bool groupIso[3]{};
    int groupFormat[3]{};
    Chr0Channel scale[3], rot[3], trans[3];
};
class Chr0File {
public:
    uint32_t version = 0, chunkSize = 0, numFrames = 0, loop = 0, scalingRule = 0;
    std::string name;
    std::vector<Chr0BoneAnim> bones;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        bones.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "CHR0", cm)) { error = "header CHR0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        int32_t dataOff = (int32_t)BrBe32(data + p); p += 4;
        if (version == 5) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        numFrames = BrBe16(data + p); p += 2;
        p += 2; // numEntries (gruppo autoritativo)
        loop = BrBe32(data + p); p += 4;
        scalingRule = BrBe32(data + p);
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        if (dataOff == 0) return true;
        std::vector<AnimGroupEntry> entries;
        if (!BrParseAnimGroup(data, size, off + (uint32_t)dataOff, entries)) { error = "gruppo CHR0 non valido"; return false; }
        const uint32_t frameLimit = numFrames + (loop ? 1u : 0u);
        for (const AnimGroupEntry& ge : entries) {
            Chr0BoneAnim bone;
            bone.name = ge.name;
            uint32_t eabs = ge.dataAbs;
            if ((uint64_t)eabs + 8 > size) continue;
            int32_t eNameOff = (int32_t)BrBe32(data + eabs);
            if (bone.name.empty() && eNameOff != 0)
                bone.name = BrReadNameField(data, size, eabs + (uint32_t)eNameOff);
            bone.code = BrBe32(data + eabs + 4);
            const uint32_t code = bone.code;
            auto bit = [&](int b) { return (code >> b) & 1u; };
            uint32_t cursor = eabs + 8;
            for (int g = 0; g < 3; ++g) {
                bone.groupExists[g] = bit(22 + g) != 0;
                bone.groupIso[g] = bit(4 + g) != 0;
                bone.groupFormat[g] = g == 0 ? (int)((code >> 25) & 3u)
                                    : g == 1 ? (int)((code >> 27) & 7u)
                                             : (int)((code >> 30) & 3u);
                if (!bone.groupExists[g]) continue;
                int axes = bone.groupIso[g] ? 1 : 3;
                for (int ax = 0; ax < axes; ++ax) {
                    Chr0Channel& ch = g == 0 ? bone.scale[ax] : g == 1 ? bone.rot[ax] : bone.trans[ax];
                    ch.present = true;
                    int fixedBit = 13 + g * 3 + (bone.groupIso[g] ? 2 : ax);
                    ch.isFixed = bit(fixedBit) != 0;
                    if ((uint64_t)cursor + 4 > size) { cursor += 4; continue; }
                    uint32_t raw = BrBe32(data + cursor);
                    if (ch.isFixed) {
                        std::memcpy(&ch.fixedValue, &raw, 4);
                    } else {
                        bool shortI6 = (g == 1 && version < 4);
                        BrParseAnimTrack(data, size, eabs + raw, bone.groupFormat[g], frameLimit, shortI6, ch.track);
                    }
                    cursor += 4;
                }
            }
            bones.push_back(bone);
        }
        return true;
    }
};

// ---------------- CLR0 ----------------
struct Clr0Target {
    bool exists = false, constant = false;
    uint32_t mask = 0, color = 0;
    std::vector<uint32_t> colors;
};
struct Clr0MaterialAnim {
    std::string name;
    uint32_t flags = 0;
    Clr0Target targets[11];
};
class Clr0File {
public:
    uint32_t version = 0, chunkSize = 0, numFrames = 0, loop = 0;
    std::string name;
    std::vector<Clr0MaterialAnim> materials;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        materials.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "CLR0", cm)) { error = "header CLR0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        int32_t dataOff = (int32_t)BrBe32(data + p); p += 4;
        if (version >= 4) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        numFrames = BrBe16(data + p); p += 2;
        p += 2; // numEntries
        loop = BrBe32(data + p);
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        if (dataOff == 0) return true;
        std::vector<AnimGroupEntry> entries;
        if (!BrParseAnimGroup(data, size, off + (uint32_t)dataOff, entries)) { error = "gruppo CLR0 non valido"; return false; }
        const uint32_t numColor = numFrames + 1;
        for (const AnimGroupEntry& ge : entries) {
            Clr0MaterialAnim mat;
            mat.name = ge.name;
            uint32_t eabs = ge.dataAbs;
            if ((uint64_t)eabs + 8 > size) continue;
            int32_t eNameOff = (int32_t)BrBe32(data + eabs);
            if (mat.name.empty() && eNameOff != 0)
                mat.name = BrReadNameField(data, size, eabs + (uint32_t)eNameOff);
            mat.flags = BrBe32(data + eabs + 4);
            uint32_t cursor = eabs + 8;
            for (int t = 0; t < 11; ++t) {
                Clr0Target& tg = mat.targets[t];
                tg.exists = ((mat.flags >> (2 * t)) & 1u) != 0;
                tg.constant = ((mat.flags >> (2 * t + 1)) & 1u) != 0;
                if (!tg.exists) continue;
                if ((uint64_t)cursor + 8 > size) break;
                tg.mask = BrBe32(data + cursor);
                uint32_t raw = BrBe32(data + cursor + 4);
                if (tg.constant) {
                    tg.color = raw;
                } else {
                    uint32_t arrAbs = cursor + 4 + raw;
                    for (uint32_t i = 0; i < numColor; ++i) {
                        uint32_t ao = arrAbs + i * 4;
                        if ((uint64_t)ao + 4 > size) break;
                        tg.colors.push_back(BrBe32(data + ao));
                    }
                }
                cursor += 8;
            }
            materials.push_back(mat);
        }
        return true;
    }
};

// ---------------- PAT0 ----------------
struct Pat0Key {
    float key = 0.0f;
    uint16_t texIndex = 0, pltIndex = 0;
};
struct Pat0Table {
    float frameScale = 0.0f;
    std::vector<Pat0Key> keys;
};
struct Pat0EntryAnim {
    std::string name;
    uint32_t flags = 0;
    std::vector<Pat0Table> tables;
};
class Pat0File {
public:
    uint32_t version = 0, chunkSize = 0, numFrames = 0, loop = 0;
    uint16_t numEntries = 0, numTexPtr = 0, numPltPtr = 0;
    std::string name;
    std::vector<std::string> textureNames, paletteNames;
    std::vector<Pat0EntryAnim> entries;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        entries.clear(); textureNames.clear(); paletteNames.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "PAT0", cm)) { error = "header PAT0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        int32_t dataOff = (int32_t)BrBe32(data + p); p += 4;
        int32_t texTableOff = (int32_t)BrBe32(data + p); p += 4;
        int32_t pltTableOff = (int32_t)BrBe32(data + p); p += 4;
        int32_t texPtrOff = (int32_t)BrBe32(data + p); p += 4;
        int32_t pltPtrOff = (int32_t)BrBe32(data + p); p += 4;
        if (version >= 4) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        numFrames = BrBe16(data + p); p += 2;
        numEntries = BrBe16(data + p); p += 2;
        numTexPtr = BrBe16(data + p); p += 2;
        numPltPtr = BrBe16(data + p); p += 2;
        loop = BrBe32(data + p);
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        textureNames = ReadStringTable(data, size, off, texTableOff, numTexPtr);
        paletteNames = ReadStringTable(data, size, off, pltTableOff, numPltPtr);
        (void)texPtrOff; (void)pltPtrOff;
        if (dataOff == 0) return true;
        std::vector<AnimGroupEntry> group;
        if (!BrParseAnimGroup(data, size, off + (uint32_t)dataOff, group)) { error = "gruppo PAT0 non valido"; return false; }
        for (const AnimGroupEntry& ge : group) {
            Pat0EntryAnim ent;
            ent.name = ge.name;
            uint32_t eabs = ge.dataAbs;
            if ((uint64_t)eabs + 8 > size) continue;
            int32_t eNameOff = (int32_t)BrBe32(data + eabs);
            if (ent.name.empty() && eNameOff != 0)
                ent.name = BrReadNameField(data, size, eabs + (uint32_t)eNameOff);
            ent.flags = BrBe32(data + eabs + 4);
            for (uint32_t ti = 0; ti < numTexPtr; ++ti) {
                uint32_t slotOff = eabs + 8 + ti * 4;
                if ((uint64_t)slotOff + 4 > size) break;
                int32_t toff = (int32_t)BrBe32(data + slotOff);
                Pat0Table table;
                uint32_t tabs = eabs + (uint32_t)toff;
                if ((uint64_t)tabs + 8 <= size) {
                    int16_t tcount = (int16_t)BrBe16(data + tabs);
                    table.frameScale = BrBeFloat(data + tabs + 4);
                    for (int32_t ki = 0; ki < tcount; ++ki) {
                        uint32_t ko = tabs + 8 + (uint32_t)ki * 8;
                        if ((uint64_t)ko + 8 > size) break;
                        Pat0Key k;
                        k.key = BrBeFloat(data + ko);
                        k.texIndex = BrBe16(data + ko + 4);
                        k.pltIndex = BrBe16(data + ko + 6);
                        table.keys.push_back(k);
                    }
                }
                ent.tables.push_back(table);
            }
            entries.push_back(ent);
        }
        return true;
    }

private:
    static std::vector<std::string> ReadStringTable(const uint8_t* data, size_t size, uint32_t chunkOff,
                                                    int32_t tableOff, uint32_t count) {
        std::vector<std::string> out;
        if (tableOff == 0) return out;
        uint32_t base = chunkOff + (uint32_t)tableOff;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t eo = base + i * 4;
            if ((uint64_t)eo + 4 > size) break;
            int32_t so = (int32_t)BrBe32(data + eo);
            out.push_back(BrReadNameField(data, size, chunkOff + (uint32_t)so));
        }
        return out;
    }
};

// ---------------- SRT0 ----------------
struct Srt0Channel {
    bool present = false, isFixed = false;
    float fixedValue = 0.0f;
    AnimTrackData track;
};
struct Srt0TextureAnim {
    uint32_t code = 0;
    Srt0Channel channels[5]; // scaleX, scaleY, rotation, transX, transY
};
struct Srt0MaterialAnim {
    std::string name;
    uint32_t textureIndices = 0, indirectIndices = 0;
    std::vector<Srt0TextureAnim> textures;
};
class Srt0File {
public:
    uint32_t version = 0, chunkSize = 0, numFrames = 0, loop = 0, matrixMode = 0;
    std::string name;
    std::vector<Srt0MaterialAnim> materials;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        materials.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "SRT0", cm)) { error = "header SRT0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        int32_t dataOff = (int32_t)BrBe32(data + p); p += 4;
        if (version >= 5) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        numFrames = BrBe16(data + p); p += 2;
        p += 2; // numEntries
        matrixMode = BrBe32(data + p); p += 4;
        loop = BrBe32(data + p);
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        if (dataOff == 0) return true;
        std::vector<AnimGroupEntry> entries;
        if (!BrParseAnimGroup(data, size, off + (uint32_t)dataOff, entries)) { error = "gruppo SRT0 non valido"; return false; }
        const uint32_t frameLimit = numFrames + (loop ? 1u : 0u);
        for (const AnimGroupEntry& ge : entries) {
            Srt0MaterialAnim mat;
            mat.name = ge.name;
            uint32_t eabs = ge.dataAbs;
            if ((uint64_t)eabs + 12 > size) continue;
            int32_t eNameOff = (int32_t)BrBe32(data + eabs);
            if (mat.name.empty() && eNameOff != 0)
                mat.name = BrReadNameField(data, size, eabs + (uint32_t)eNameOff);
            mat.textureIndices = BrBe32(data + eabs + 4);
            mat.indirectIndices = BrBe32(data + eabs + 8);
            uint32_t cursor = eabs + 12;
            auto parseTexture = [&]() {
                Srt0TextureAnim tex;
                if ((uint64_t)cursor + 4 > size) return tex;
                uint32_t tabs = cursor;
                tex.code = BrBe32(data + tabs);
                const uint32_t code = tex.code;
                auto bit = [&](int b) { return (code >> b) & 1u; };
                bool hasScale = bit(1) == 0;
                bool hasRot = bit(2) == 0;
                bool hasTrans = bit(3) == 0;
                bool iso = bit(4) != 0;
                uint32_t slot = tabs + 4;
                uint32_t end = slot;
                auto readSlot = [&](Srt0Channel& ch, bool fixed) {
                    ch.present = true;
                    ch.isFixed = fixed;
                    if ((uint64_t)slot + 4 > size) { slot += 4; return; }
                    uint32_t raw = BrBe32(data + slot);
                    if (fixed) {
                        std::memcpy(&ch.fixedValue, &raw, 4);
                    } else {
                        BrParseAnimTrack(data, size, slot + raw, 3, frameLimit, false, ch.track);
                        uint32_t tend = slot + raw + 8 + (uint32_t)ch.track.keyValues.size() * 12;
                        if (tend > end) end = tend;
                    }
                    slot += 4;
                };
                if (hasScale) {
                    if (iso) readSlot(tex.channels[0], bit(5) != 0);
                    else {
                        readSlot(tex.channels[0], bit(5) != 0);
                        readSlot(tex.channels[1], bit(6) != 0);
                    }
                }
                if (hasRot) readSlot(tex.channels[2], bit(7) != 0);
                if (hasTrans) {
                    readSlot(tex.channels[3], bit(8) != 0);
                    readSlot(tex.channels[4], bit(9) != 0);
                }
                cursor = std::max(slot, end);
                return tex;
            };
            for (int i = 0; i < 8; ++i)
                if (mat.textureIndices & (1u << i)) mat.textures.push_back(parseTexture());
            for (int i = 0; i < 3; ++i)
                if (mat.indirectIndices & (1u << i)) mat.textures.push_back(parseTexture());
            materials.push_back(mat);
        }
        return true;
    }
};

// ---------------- SHP0 ----------------
struct Shp0Target {
    std::string name;
    int16_t nameIndex = 0;
    bool isFixed = false;
    float fixedValue = 0.0f;
    float recip = 0.0f;
    std::vector<std::array<float, 3>> vertices;
};
struct Shp0EntryAnim {
    std::string name;
    uint32_t flags = 0, fixedFlags = 0;
    std::vector<Shp0Target> targets;
};
class Shp0File {
public:
    uint32_t version = 0, chunkSize = 0, numFrames = 0, loop = 0;
    std::string name;
    std::vector<Shp0EntryAnim> entries;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        entries.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "SHP0", cm)) { error = "header SHP0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        int32_t dataOff = (int32_t)BrBe32(data + p); p += 4;
        int32_t stringListOff = (int32_t)BrBe32(data + p); p += 4;
        if (version >= 4) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        numFrames = BrBe16(data + p); p += 2;
        p += 2; // numEntries
        loop = BrBe32(data + p);
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        auto stringAt = [&](int32_t idx) -> std::string {
            if (idx < 0 || stringListOff == 0) return "";
            uint32_t eo = off + (uint32_t)stringListOff + (uint32_t)idx * 4;
            if ((uint64_t)eo + 4 > size) return "";
            int32_t so = (int32_t)BrBe32(data + eo);
            return BrReadNameField(data, size, off + (uint32_t)so);
        };
        if (dataOff == 0) return true;
        std::vector<AnimGroupEntry> group;
        if (!BrParseAnimGroup(data, size, off + (uint32_t)dataOff, group)) { error = "gruppo SHP0 non valido"; return false; }
        for (const AnimGroupEntry& ge : group) {
            Shp0EntryAnim ent;
            ent.name = ge.name;
            uint32_t eabs = ge.dataAbs;
            if ((uint64_t)eabs + 0x14 > size) continue;
            ent.flags = BrBe32(data + eabs);
            int32_t eNameOff = (int32_t)BrBe32(data + eabs + 4);
            if (ent.name.empty() && eNameOff != 0)
                ent.name = BrReadNameField(data, size, eabs + (uint32_t)eNameOff);
            int16_t numIndices = (int16_t)BrBe16(data + eabs + 0x0A);
            ent.fixedFlags = BrBe32(data + eabs + 0x0C);
            int32_t indicesOff = (int32_t)BrBe32(data + eabs + 0x10);
            uint32_t indicesAbs = eabs + (uint32_t)indicesOff;
            uint32_t offsetsAbs = indicesAbs - (uint32_t)numIndices * 4u;
            for (int32_t i = 0; i < numIndices; ++i) {
                Shp0Target t;
                uint32_t slotAbs = offsetsAbs + (uint32_t)i * 4;
                uint32_t idxAbs = indicesAbs + (uint32_t)i * 2;
                t.nameIndex = ((uint64_t)idxAbs + 2 <= size) ? (int16_t)BrBe16(data + idxAbs) : (int16_t)-1;
                t.name = stringAt(t.nameIndex);
                t.isFixed = ((ent.fixedFlags >> i) & 1u) != 0;
                if ((uint64_t)slotAbs + 4 > size) { ent.targets.push_back(t); continue; }
                uint32_t raw = BrBe32(data + slotAbs);
                if (t.isFixed) {
                    std::memcpy(&t.fixedValue, &raw, 4);
                } else {
                    uint32_t blk = slotAbs + raw;
                    if ((uint64_t)blk + 8 <= size) {
                        int16_t nv = (int16_t)BrBe16(data + blk);
                        t.recip = BrBeFloat(data + blk + 4);
                        for (int32_t vi = 0; vi < nv; ++vi) {
                            uint32_t vo = blk + 8 + (uint32_t)vi * 12;
                            if ((uint64_t)vo + 12 > size) break;
                            std::array<float, 3> v{BrBeFloat(data + vo), BrBeFloat(data + vo + 4), BrBeFloat(data + vo + 8)};
                            t.vertices.push_back(v);
                        }
                    }
                }
                ent.targets.push_back(t);
            }
            entries.push_back(ent);
        }
        return true;
    }
};

// ---------------- VIS0 ----------------
struct Vis0EntryAnim {
    std::string name;
    uint32_t flags = 0;
    bool constant = false, constVisible = false;
    std::vector<uint8_t> frames; // 0/1 per-frame (solo se non costante)
};
class Vis0File {
public:
    uint32_t version = 0, chunkSize = 0, numFrames = 0, loop = 0;
    std::string name;
    std::vector<Vis0EntryAnim> entries;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        entries.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "VIS0", cm)) { error = "header VIS0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        int32_t dataOff = (int32_t)BrBe32(data + p); p += 4;
        if (version >= 4) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        numFrames = BrBe16(data + p); p += 2;
        p += 2; // numEntries
        loop = BrBe32(data + p);
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        if (dataOff == 0) return true;
        std::vector<AnimGroupEntry> group;
        if (!BrParseAnimGroup(data, size, off + (uint32_t)dataOff, group)) { error = "gruppo VIS0 non valido"; return false; }
        const uint32_t frameLimit = numFrames + (loop ? 1u : 0u);
        for (const AnimGroupEntry& ge : group) {
            Vis0EntryAnim e;
            e.name = ge.name;
            uint32_t eabs = ge.dataAbs;
            if ((uint64_t)eabs + 8 > size) continue;
            int32_t eNameOff = (int32_t)BrBe32(data + eabs);
            if (e.name.empty() && eNameOff != 0)
                e.name = BrReadNameField(data, size, eabs + (uint32_t)eNameOff);
            e.flags = BrBe32(data + eabs + 4);
            e.constant = (e.flags & 2u) != 0;
            e.constVisible = (e.flags & 1u) != 0;
            if (!e.constant) {
                for (uint32_t fi = 0; fi < frameLimit; ++fi) {
                    uint32_t bo = eabs + 8 + fi / 8;
                    if (bo >= size) break;
                    e.frames.push_back((uint8_t)(((data[bo] >> (7 - (fi & 7))) & 1u) ? 1 : 0));
                }
            }
            entries.push_back(e);
        }
        return true;
    }
};

// ---------------- SCN0 ----------------
struct Scn0Folder {
    std::string name;
    std::vector<std::pair<std::string, uint32_t>> resources; // nome, offset assoluto dati
};
class Scn0File {
public:
    uint32_t version = 0, chunkSize = 0;
    uint32_t dataOffset = 0, lightSetOffset = 0, ambLightOffset = 0, lightOffset = 0, fogOffset = 0, cameraOffset = 0;
    uint16_t frameCount = 0, specLightCount = 0;
    int32_t loop = 0;
    int16_t lightSetCount = 0, ambientCount = 0, lightCount = 0, fogCount = 0, cameraCount = 0;
    std::string name;
    std::vector<Scn0Folder> folders;
    std::string error;

    bool ParseAt(const uint8_t* data, size_t size, uint32_t off) {
        error.clear();
        folders.clear();
        AnimCommon cm;
        if (!BrParseAnimCommon(data, size, off, "SCN0", cm)) { error = "header SCN0 non valido"; return false; }
        version = cm.version;
        chunkSize = cm.size;
        uint32_t p = off + 0x10;
        dataOffset = BrBe32(data + p); p += 4;
        lightSetOffset = BrBe32(data + p); p += 4;
        ambLightOffset = BrBe32(data + p); p += 4;
        lightOffset = BrBe32(data + p); p += 4;
        fogOffset = BrBe32(data + p); p += 4;
        cameraOffset = BrBe32(data + p); p += 4;
        if (version >= 5) p += 4; // userDataOffset
        int32_t stringOff = (int32_t)BrBe32(data + p); p += 4;
        p += 4; // origPathOffset
        frameCount = BrBe16(data + p); p += 2;
        specLightCount = BrBe16(data + p); p += 2;
        loop = (int32_t)BrBe32(data + p); p += 4;
        lightSetCount = (int16_t)BrBe16(data + p); p += 2;
        ambientCount = (int16_t)BrBe16(data + p); p += 2;
        lightCount = (int16_t)BrBe16(data + p); p += 2;
        fogCount = (int16_t)BrBe16(data + p); p += 2;
        cameraCount = (int16_t)BrBe16(data + p); p += 2;
        if (stringOff != 0) name = BrReadNameField(data, size, off + (uint32_t)stringOff);
        if (dataOffset == 0) return true;
        std::vector<AnimGroupEntry> folderEntries;
        if (!BrParseAnimGroup(data, size, off + dataOffset, folderEntries)) { error = "gruppo SCN0 non valido"; return false; }
        for (const AnimGroupEntry& fe : folderEntries) {
            Scn0Folder folder;
            folder.name = fe.name;
            std::vector<AnimGroupEntry> res;
            if (BrParseAnimGroup(data, size, fe.dataAbs, res)) {
                for (const AnimGroupEntry& r : res) folder.resources.push_back({r.name, r.dataAbs});
            }
            folders.push_back(folder);
        }
        return true;
    }
};

} // namespace WiiPort
