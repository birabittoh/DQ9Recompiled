// nsbmd.h — reading and patching Nitro models (NSBMD) for the hooks that give
// the game a model of their own (detailed_models.cpp, detailed_parts.h,
// outfit_figures.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "l5_archive.h"

namespace nsbmd {

using l5::Bytes;
using l5::U16;
using l5::U32;

// The runner's texture page `page` as it goes in a POLYGON_ATTR (runner
// gpu3d.h: bits 21-23 and 30-31, which the DS ignores).
constexpr uint32_t PageAttrBits(uint32_t page) {
    return ((page & 7u) << 21) | ((page & 0x18u) << 27);
}

// The NSBMD's section `tag`, or 0.
inline size_t Section(const Bytes& d, const char* tag) {
    if (d.size() < 0x10 || std::memcmp(d.data(), "BMD0", 4)) return 0;
    const size_t count = U16(&d[0x0E]);
    for (size_t i = 0; i < count && 0x10 + 4 * i + 4 <= d.size(); ++i) {
        const size_t at = U32(&d[0x10 + 4 * i]);
        if (at + 8 <= d.size() && !std::memcmp(&d[at], tag, 4)) return at;
    }
    return 0;
}

// The names of a Nitro info block's entries.
inline bool InfoNames(const Bytes& d, size_t pos, std::vector<std::string>* out) {
    if (pos + 12 > d.size()) return false;
    const size_t count = d[pos + 1];
    size_t p = pos + 12 + 4 * count;
    if (p + 4 > d.size()) return false;
    const size_t names = p + 4 + size_t{U16(&d[p])} * count;
    if (names + 16 * count > d.size()) return false;
    out->clear();
    for (size_t i = 0; i < count; ++i) {
        const char* n = reinterpret_cast<const char*>(&d[names + 16 * i]);
        out->emplace_back(n, strnlen(n, 16));
    }
    return true;
}

// Where a Nitro info block's entries' data are, and how many.
inline bool InfoData(const Bytes& d, size_t pos, size_t datum, std::vector<size_t>* out) {
    if (pos + 12 > d.size()) return false;
    const size_t count = d[pos + 1];
    const size_t p = pos + 12 + 4 * count;
    if (p + 4 > d.size() || U16(&d[p]) != datum || p + 4 + datum * count > d.size()) return false;
    out->clear();
    for (size_t i = 0; i < count; ++i) out->push_back(p + 4 + datum * i);
    return true;
}

// Where the first model starts, or 0.
inline size_t FirstModel(const Bytes& d) {
    const size_t mdl = Section(d, "MDL0");
    if (!mdl || mdl + 8 + 16 > d.size()) return 0;
    const size_t count = d[mdl + 8 + 1];
    const size_t first = mdl + 8 + 12 + 4 * count + 4;  // its datum
    if (!count || first + 4 > d.size()) return 0;
    const size_t base = mdl + U32(&d[first]);
    return base + 0x40 <= d.size() ? base : 0;
}

inline void Set32(Bytes* b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) (*b)[at + i] = uint8_t(v >> (8 * i));
}
inline void Set16(Bytes* b, size_t at, uint32_t v) {
    (*b)[at] = uint8_t(v);
    (*b)[at + 1] = uint8_t(v >> 8);
}

// A model made to take its textures from a texture page.
struct Model {
    Bytes nsbmd;                  // TEX0 sizes 0, materials on the page
    Bytes tex, pal;               // its texture and palette bytes
    std::vector<size_t> tex_at;   // its texture dictionary's params (u32)
    std::vector<size_t> pal_at;   // its palette dictionary's offsets (u16)
};

inline bool PageModel(const Bytes& d, uint32_t page, Model* m) {
    m->nsbmd = d;
    const size_t base = FirstModel(d);
    if (!base) return false;
    const size_t mats = base + U32(&d[base + 8]);
    std::vector<size_t> mat_at;
    if (mats + 4 > d.size() || !InfoData(d, mats + 4, 4, &mat_at)) return false;
    for (size_t at : mat_at) {
        const size_t mat = mats + U32(&d[at]);
        if (mat + 20 > d.size()) return false;
        Set32(&m->nsbmd, mat + 12, U32(&d[mat + 12]) | PageAttrBits(page));
        Set32(&m->nsbmd, mat + 16, U32(&d[mat + 16]) | PageAttrBits(page));
    }
    m->tex.clear();
    m->pal.clear();
    m->tex_at.clear();
    m->pal_at.clear();
    const size_t t = Section(d, "TEX0");
    if (!t) return true;  // no textures
    if (t + 0x3C > d.size()) return false;
    if (U16(&d[t + 0x1C])) return false;  // 4x4 textures: none have any
    const size_t tex_size = size_t{U16(&d[t + 0x0C])} << 3, tex_data = t + U32(&d[t + 0x14]);
    const size_t pal_size = size_t{U16(&d[t + 0x30])} << 3, pal_data = t + U32(&d[t + 0x38]);
    if (tex_data + tex_size > d.size() || pal_data + pal_size > d.size()) return false;
    m->tex.assign(d.begin() + tex_data, d.begin() + tex_data + tex_size);
    m->pal.assign(d.begin() + pal_data, d.begin() + pal_data + pal_size);
    if (!InfoData(d, t + U16(&d[t + 0x0E]), 8, &m->tex_at) ||
        !InfoData(d, t + U32(&d[t + 0x34]), 4, &m->pal_at))
        return false;
    Set16(&m->nsbmd, t + 0x0C, 0);
    Set16(&m->nsbmd, t + 0x30, 0);
    return true;
}

// Cuts a PageModel's texture and palette bytes off its file (the page has
// them). False if something follows them.
inline bool CutTextures(Model* m) {
    Bytes& d = m->nsbmd;
    const size_t t = Section(d, "TEX0");
    if (!t) return true;
    const size_t tex = t + U32(&d[t + 0x14]), pal = t + U32(&d[t + 0x38]);
    if (tex > pal || pal + m->pal.size() != d.size()) return false;
    d.resize(tex);
    Set32(&d, t + 4, uint32_t(d.size() - t));
    Set32(&d, 8, uint32_t(d.size()));
    return true;
}

// Moves a PageModel's textures to `tex` / `pal` bytes into the page.
inline void PlaceTextures(Model* m, uint32_t tex, uint32_t pal) {
    for (size_t at : m->tex_at) Set32(&m->nsbmd, at, U32(&m->nsbmd[at]) + (tex >> 3));
    for (size_t at : m->pal_at) Set16(&m->nsbmd, at, U16(&m->nsbmd[at]) + (pal >> 3));
}

// The bytes a render command (SBC) takes after its opcode, or -1.
inline int CommandArgs(const Bytes& d, size_t at) {
    switch (d[at]) {
        case 0x00: case 0x01: case 0x0B: case 0x2B: case 0x40: case 0x80: return 0;
        case 0x03: case 0x04: case 0x05: case 0x07: case 0x08: case 0x24: case 0x44: return 1;
        case 0x02: case 0x0C: case 0x0D: case 0x27: case 0x28: case 0x47: case 0x48: return 2;
        case 0x06: case 0x67: case 0x68: return 3;
        case 0x26: case 0x46: return 4;
        case 0x66: return 5;
        case 0x09: return at + 2 < d.size() ? 2 + 3 * d[at + 2] : -1;
        default: return -1;
    }
}

// Leaves a model its first `count` joints. The others must only hold a mesh,
// unmoved on the root as the last of the first ones is, which then stands for
// them.
inline bool FoldJoints(Bytes* d, size_t count) {
    const size_t base = FirstModel(*d);
    std::vector<size_t> data;
    if (!base || !count || !InfoData(*d, base + 0x40, 4, &data) || data.size() < count) return false;
    for (size_t i = count - 1; i < data.size(); ++i) {
        const size_t at = base + 0x40 + U32(&(*d)[data[i]]);
        if (at + 2 > d->size() || (U16(&(*d)[at]) & 7u) != 7u) return false;
    }
    std::vector<size_t> joints;  // where the commands name one
    const size_t end = base + U32(&(*d)[base + 8]);
    for (size_t p = base + U32(&(*d)[base + 4]); p < end && (*d)[p] != 0x01;) {
        const int n = CommandArgs(*d, p);
        if (n < 0 || p + 1 + size_t(n) > end) return false;
        const uint8_t kind = (*d)[p] & 0x1F;
        if (kind == 0x02 || (kind >= 0x06 && kind <= 0x08)) joints.push_back(p + 1);
        if (kind == 0x06 && ((*d)[p + 2] >= count || ((*d)[p + 1] >= count - 1 && (*d)[p + 2])))
            return false;
        p += 1 + size_t(n);
    }
    for (size_t p : joints)
        if ((*d)[p] >= count) (*d)[p] = uint8_t(count - 1);
    (*d)[base + 0x17] = uint8_t(count);
    return true;
}

}  // namespace nsbmd
