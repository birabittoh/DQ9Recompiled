// detailed_parts.h — the equipment screen's character parts (`d_`, in
// data/pack_lv5/chara_pd.gp2) made to take the place of the field's (`p_`), for
// detailed_characters.cpp. Nothing here touches guest memory.
//
// The two kinds differ in more than their detail:
// * The field's bodies have 14 joints, these 21: figure::Refit puts them on
//   the field's, which the animations address by index.
// * Hands and feet are only pictures on the field's torso and legs, and models
//   here: they are merged into the torso and the legs (Merge). All these parts
//   have one skeleton, so the hands can use the torso's matrices.
// * They stand a fifth taller (kRise). Everything keeps its own size, and what
//   comes from the field (places, weapons without a model here) grows by it.
// * Shields and weapons are made for the joints weaponL / weaponR, which the
//   field has not, and some kinds of weapon are turned (WeaponKind).
//
// Textures go to a texture page (runner gpu3d.h). The game binds a model's
// materials to its textures by name when it sets it up; here that is done
// beforehand (Bind) and the model left with an empty texture block, so that
// the game takes no texture memory for it and its own skin, hair and eye
// colours, which it writes to a model's palette, have nowhere to go. They are
// written here (Colour), to the same palette entries as the game does.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

#include "figure_model.h"
#include "l5_archive.h"
#include "nsbmd.h"

namespace detailed {

using nsbmd::Bytes;
using nsbmd::Set16;
using nsbmd::Set32;
using nsbmd::U16;
using nsbmd::U32;

// The height of these models' waist against the field's.
constexpr double kRise = 10.822265625 / 8.991943359375;
// How big the characters are drawn: 1 as on the equipment screen, 1 / kRise as
// tall as the field's.
constexpr double kWhole = 1.0;

// Character parts, in the order of the game's tables (0x02072B0C).
enum Part {
    kTorso, kLegs, kFace, kHair, kHairColour, kHands, kFeet, kHead, kWeapon, kShield, kParts
};

// Weapon kinds, as the game numbers them.
enum WeaponKind { kSpear = 1, kWhip = 4, kStave = 5, kBow = 11 };

// What a character wears (item ids, -1 for none) and looks like.
struct Look {
    std::array<int, 9> items{};  // torso, legs, face, hair, hands, feet, head, weapon, shield
    int female = 0, skin = 0, eyes = 0, hair_colour = 0;
    int underwear = 0;           // which one, with no torso on
    int weapon_kind = 0;
};

// ---- A model taken apart ----------------------------------------------------

struct Model {
    Bytes top;                       // the header (0x40 bytes) and the joints
    Bytes cmds;                      // the render commands, without their end
    std::vector<Bytes> materials;
    std::vector<Bytes> shapes;       // 16 bytes, then the display list
    Bytes binds;                     // the inverse bind table, 84 bytes each
    Bytes tex, pal;
};

struct TextureRef {
    std::string name;
    std::vector<int> materials;
};

// The materials that use each name of a material block's texture (which = 0) or
// palette (1) list.
inline bool MaterialLists(const Bytes& d, size_t mats, int which, std::vector<TextureRef>* out) {
    std::vector<std::string> names;
    std::vector<size_t> at;
    const size_t dict = mats + U16(&d[mats + 2 * which]);
    if (!nsbmd::InfoNames(d, dict, &names) || !nsbmd::InfoData(d, dict, 4, &at)) return false;
    out->clear();
    for (size_t i = 0; i < names.size(); ++i) {
        TextureRef r{names[i], {}};
        const size_t list = mats + U16(&d[at[i]]), count = d[at[i] + 2];
        if (list + count > d.size()) return false;
        for (size_t k = 0; k < count; ++k) r.materials.push_back(d[list + k]);
        out->push_back(std::move(r));
    }
    return true;
}

// The textures and palettes of a file with a TEX0 (NSBMD or NSBTX).
struct Textures {
    Bytes tex, pal;
    std::vector<std::string> tex_names, pal_names;
    std::vector<std::array<uint32_t, 2>> params;    // format, sizes, place; sizes
    std::vector<std::array<uint32_t, 2>> palettes;  // place, 1 for four colours
};

inline bool ReadTextures(const Bytes& d, Textures* t) {
    *t = {};
    if (d.size() < 0x14) return false;
    size_t at = 0;
    for (size_t i = 0; i < U16(&d[0x0E]) && 0x14 + 4 * i <= d.size(); ++i) {
        const size_t s = U32(&d[0x10 + 4 * i]);
        if (s + 0x3C <= d.size() && !std::memcmp(&d[s], "TEX0", 4)) at = s;
    }
    if (!at) return true;  // none
    if (U16(&d[at + 0x1C])) return false;  // 4x4 textures: none have any
    const size_t tex = at + U32(&d[at + 0x14]), tex_size = size_t{U16(&d[at + 0x0C])} << 3;
    const size_t pal = at + U32(&d[at + 0x38]), pal_size = size_t{U16(&d[at + 0x30])} << 3;
    if (tex + tex_size > d.size() || pal + pal_size > d.size()) return false;
    t->tex.assign(d.begin() + tex, d.begin() + tex + tex_size);
    t->pal.assign(d.begin() + pal, d.begin() + pal + pal_size);
    std::vector<size_t> ta, pa;
    const size_t td = at + U16(&d[at + 0x0E]), pd = at + U32(&d[at + 0x34]);
    if (!nsbmd::InfoNames(d, td, &t->tex_names) || !nsbmd::InfoData(d, td, 8, &ta) ||
        !nsbmd::InfoNames(d, pd, &t->pal_names) || !nsbmd::InfoData(d, pd, 4, &pa))
        return false;
    for (size_t p : ta) t->params.push_back({U32(&d[p]), U32(&d[p + 4])});
    for (size_t p : pa) t->palettes.push_back({U16(&d[p]), U16(&d[p + 2])});
    return true;
}

// The model of an NSBMD, its materials on texture page `page`.
inline bool TakeApart(const Bytes& d, uint32_t page, Model* m) {
    *m = {};
    const size_t base = nsbmd::FirstModel(d);
    if (!base) return false;
    const uint32_t size = U32(&d[base]), sbc = U32(&d[base + 4]), mat = U32(&d[base + 8]),
                   shp = U32(&d[base + 12]), evp = U32(&d[base + 16]);
    if (!(0x40 <= sbc && sbc < mat && mat < shp && shp < evp) || evp > size ||
        base + size > d.size())
        return false;
    m->top.assign(d.begin() + base, d.begin() + base + sbc);
    size_t p = base + sbc;
    while (p < base + mat && d[p] != 0x01) {
        const int n = nsbmd::CommandArgs(d, p);
        if (n < 0 || p + 1 + n > base + mat) return false;
        m->cmds.insert(m->cmds.end(), d.begin() + p, d.begin() + p + 1 + n);
        p += 1 + n;
    }
    const size_t mats = base + mat, shps = base + shp;
    std::vector<size_t> at;
    if (!nsbmd::InfoData(d, mats + 4, 4, &at)) return false;
    for (size_t a : at) {
        const size_t q = mats + U32(&d[a]);
        if (q + 44 > d.size() || q + U16(&d[q + 2]) > d.size() || U16(&d[q + 2]) < 44) return false;
        Bytes one(d.begin() + q, d.begin() + q + U16(&d[q + 2]));
        for (size_t k : {12, 16}) Set32(&one, k, U32(&one[k]) | nsbmd::PageAttrBits(page));
        m->materials.push_back(std::move(one));
    }
    if (!nsbmd::InfoData(d, shps, 4, &at)) return false;
    for (size_t a : at) {
        const size_t q = shps + U32(&d[a]);
        if (q + 16 > d.size()) return false;
        const size_t list = q + U32(&d[q + 8]), len = U32(&d[q + 12]);
        if (list + len > d.size()) return false;
        Bytes one(d.begin() + q, d.begin() + q + 16);
        Set32(&one, 8, 16);
        one.insert(one.end(), d.begin() + list, d.begin() + list + len);
        m->shapes.push_back(std::move(one));
    }
    m->binds.assign(d.begin() + base + evp, d.begin() + base + evp + (size - evp) / 84 * 84);
    return true;
}

// Binds the materials of `m`, read from `d`, to the textures in `t`, as the
// game does by name (0x020B2FAC, 0x020B3320). A picture of another file (hair)
// has other names: `any`, its first texture is everybody's.
inline bool Bind(const Bytes& d, const Textures& t, bool any, Model* m) {
    const size_t base = nsbmd::FirstModel(d), mats = base + U32(&d[base + 8]);
    if (any && (t.params.empty() || t.palettes.empty())) return false;
    std::vector<TextureRef> list;
    for (int which = 0; which < 2; ++which) {
        if (!MaterialLists(d, mats, which, &list)) return false;
        const auto& names = which ? t.pal_names : t.tex_names;
        for (const TextureRef& r : list) {
            size_t i = any ? 0 : size_t(std::find(names.begin(), names.end(), r.name) - names.begin());
            if (i >= names.size()) return false;
            for (int k : r.materials) {
                if (size_t(k) >= m->materials.size()) return false;
                Bytes& one = m->materials[size_t(k)];
                if (which) {
                    // In 8 byte steps for four colours, else 16.
                    const auto& p = t.palettes[i];
                    Set16(&one, 28, p[1] & 1u ? p[0] : p[0] >> 1);
                    continue;
                }
                Set32(&one, 20, U32(&one[20]) | t.params[i][0]);
                for (int side = 0; side < 2; ++side) {
                    const uint32_t have = t.params[i][1] >> (11 * side) & 0x7FFu;
                    const uint32_t want = U16(&one[32 + 2 * size_t(side)]);
                    Set32(&one, 36 + 4 * size_t(side), want ? (have << 12) / want : 4096u);
                }
            }
        }
    }
    m->tex = t.tex;
    m->pal = t.pal;
    return true;
}

// Moves a bound model's textures to `tex` / `pal` bytes into the page (both
// multiples of 16).
inline void MoveTextures(Model* m, uint32_t tex, uint32_t pal) {
    for (Bytes& one : m->materials) {
        if (!(U32(&one[20]) >> 26 & 7u)) continue;  // no texture
        const bool four = (U32(&one[20]) >> 26 & 7u) == 2u;
        Set32(&one, 20, U32(&one[20]) + (tex >> 3));
        Set16(&one, 28, U16(&one[28]) + (pal >> (four ? 3 : 4)));
    }
}

// ---- And put together again -------------------------------------------------

inline void Put16(Bytes* b, uint32_t v) {
    b->push_back(uint8_t(v));
    b->push_back(uint8_t(v >> 8));
}
inline void Put32(Bytes* b, uint32_t v) {
    Put16(b, v & 0xFFFFu);
    Put16(b, v >> 16);
}
inline void Align(Bytes* b) {
    while (b->size() % 4) b->push_back(0);
}

// A Nitro dictionary of u32s, `letter` and the index the names. Its search tree
// finds nothing: the game takes these by index.
inline void PutDictionary(Bytes* b, const std::vector<uint32_t>& data, char letter) {
    const uint32_t n = uint32_t(data.size());
    b->push_back(0);
    b->push_back(uint8_t(n));
    Put16(b, 16 + 24 * n);
    Put16(b, 8);
    Put16(b, 12 + 4 * n);
    for (uint32_t i = 0; i <= n; ++i) Put32(b, 0x7Fu);
    Put16(b, 4);
    Put16(b, 4 + 4 * n);
    for (uint32_t v : data) Put32(b, v);
    for (uint32_t i = 0; i < n; ++i) {
        char name[16] = {};
        std::snprintf(name, sizeof name, "%c%u", letter, i);
        b->insert(b->end(), name, name + 16);
    }
}

// The file: the model and a texture block of size 0 (with room for the colours
// the game writes to a face's palette, 0x02099E28). Every file has its model
// at the same place.
inline Bytes Write(const Model& m) {
    Bytes body = m.top;
    Align(&body);
    const uint32_t sbc = uint32_t(body.size());
    body.insert(body.end(), m.cmds.begin(), m.cmds.end());
    body.push_back(0x01);
    Align(&body);

    const uint32_t mat = uint32_t(body.size());
    const uint32_t mats = uint32_t(m.materials.size()), shps = uint32_t(m.shapes.size());
    std::vector<uint32_t> at;
    uint32_t next = 4 + (16 + 24 * mats) + 2 * 16;
    for (const Bytes& one : m.materials) {
        at.push_back(next);
        next += (uint32_t(one.size()) + 3u) & ~3u;
    }
    Put16(&body, 4 + 16 + 24 * mats);
    Put16(&body, 4 + 16 + 24 * mats + 16);
    PutDictionary(&body, at, 'm');
    PutDictionary(&body, {}, 't');
    PutDictionary(&body, {}, 'p');
    for (const Bytes& one : m.materials) {
        body.insert(body.end(), one.begin(), one.end());
        Align(&body);
    }

    const uint32_t shp = uint32_t(body.size());
    at.clear();
    next = 16 + 24 * shps;
    for (const Bytes& one : m.shapes) {
        at.push_back(next);
        next += (uint32_t(one.size()) + 3u) & ~3u;
    }
    PutDictionary(&body, at, 's');
    for (const Bytes& one : m.shapes) {
        body.insert(body.end(), one.begin(), one.end());
        Align(&body);
    }
    const uint32_t evp = uint32_t(body.size());
    body.insert(body.end(), m.binds.begin(), m.binds.end());
    Set32(&body, 0, uint32_t(body.size()));
    Set32(&body, 4, sbc);
    Set32(&body, 8, mat);
    Set32(&body, 12, shp);
    Set32(&body, 16, evp);
    body[0x18] = uint8_t(mats);
    body[0x19] = uint8_t(shps);

    constexpr uint32_t kMdl = 0x18, kDict = 40, kScratch = 64;
    Bytes out = {'B', 'M', 'D', '0', 0xFF, 0xFE, 0x02, 0x00};
    const uint32_t tex = kMdl + 8 + kDict + uint32_t(body.size());
    const uint32_t tex_size = 0x3C + 2 * 16 + kScratch;
    Put32(&out, tex + tex_size);
    Put16(&out, 0x10);
    Put16(&out, 2);
    Put32(&out, kMdl);
    Put32(&out, tex);
    out.insert(out.end(), {'M', 'D', 'L', '0'});
    Put32(&out, tex - kMdl);
    PutDictionary(&out, {8 + kDict}, 'd');
    out.insert(out.end(), body.begin(), body.end());
    Bytes t(0x3C);
    std::memcpy(t.data(), "TEX0", 4);
    Set32(&t, 4, tex_size);
    Set16(&t, 0x0E, 0x3C);
    Set32(&t, 0x14, 0x3C + 32);
    Set16(&t, 0x1E, 0x3C);
    Set32(&t, 0x24, 0x3C + 32);
    Set32(&t, 0x28, 0x3C + 32);
    Set32(&t, 0x34, 0x3C + 16);
    Set32(&t, 0x38, 0x3C + 32);
    PutDictionary(&t, {}, 't');
    PutDictionary(&t, {}, 'p');
    t.resize(tex_size);
    out.insert(out.end(), t.begin(), t.end());
    return out;
}

// ---- Merging ----------------------------------------------------------------

// The parameters of a geometry command in a display list, or -1.
inline int ListParams(uint8_t op) {
    switch (op) {
        case 0x00: case 0x11: case 0x15: case 0x41: return 0;
        case 0x10: case 0x12: case 0x13: case 0x14: case 0x20: case 0x21: case 0x22:
        case 0x24: case 0x25: case 0x26: case 0x27: case 0x28: case 0x29: case 0x2A:
        case 0x2B: case 0x30: case 0x31: case 0x32: case 0x33: case 0x40: return 1;
        case 0x23: return 2;
        case 0x1B: case 0x1C: return 3;
        default: return -1;
    }
}

// The matrices a display list restores: their slots, by `slot` (the DS's number
// to ours; -1: unknown).
inline bool MoveSlots(Bytes* shape, const int* slot) {
    size_t p = 16;
    while (p + 4 <= shape->size()) {
        const uint8_t ops[4] = {(*shape)[p], (*shape)[p + 1], (*shape)[p + 2], (*shape)[p + 3]};
        p += 4;
        for (uint8_t op : ops) {
            const int n = ListParams(op);
            if (n < 0 || p + 4 * size_t(n) > shape->size() || op == 0x13) return false;
            if (op == 0x14) {
                const int to = slot[U32(&(*shape)[p]) & 31u];
                if (to < 0) return false;
                Set32(shape, p, uint32_t(to));
            }
            p += 4 * size_t(n);
        }
    }
    return p == shape->size();
}

// Puts `add` (as it comes from the ROM, `add_file`) into `m`, which is
// `m_file` refitted to `donor`: its mesh, drawn after the other's with the
// matrices of the other's joints of the same name, and with blended matrices
// of its own in the slots that are free by then.
inline bool Merge(Model* m, const Bytes& m_file, Model add, const Bytes& add_file,
                  const Bytes& donor) {
    figure::Skeleton to, from, on;
    if (!figure::ReadSkeleton(m_file, &to) || !figure::ReadSkeleton(add_file, &from) ||
        !figure::ReadSkeleton(donor, &on))
        return false;
    std::array<int, 32> slot;
    slot.fill(-1);
    std::array<bool, 32> taken{};
    for (const figure::Joint& j : to.joints)
        if (j.slot < 31) taken[size_t(j.slot)] = true;
    std::vector<int> joint_slot(from.joints.size(), -1);
    for (size_t i = 0; i < from.joints.size(); ++i) {
        const int j = i == 1 ? 1 : to.Find(from.joints[i].name);
        if (j < 0) continue;  // one torso has no skirt joint: hands do not use it
        if (from.joints[i].slot >= 31 || to.joints[size_t(j)].slot >= 31) return false;
        joint_slot[i] = to.joints[size_t(j)].slot;
    }

    const size_t mats = m->materials.size(), shps = m->shapes.size();
    const uint32_t up = U32(&m->top[0x1C]), add_up = U32(&add.top[0x1C]);
    int most = m->top[0x1A];
    const auto free_slot = [&] {
        for (int s = 0; s < 31; ++s) {
            if (taken[size_t(s)]) continue;
            taken[size_t(s)] = true;
            most = std::max(most, s + 1);
            return s;
        }
        return -1;
    };
    std::unordered_map<int, int> bind;
    const auto put_bind = [&](const uint8_t* entry) {
        const int at = int(m->binds.size() / 84);
        m->binds.insert(m->binds.end(), entry, entry + 84);
        return at;
    };
    std::vector<bool> moved(add.shapes.size());
    int now = -1;       // the slot of the matrix the commands have made current
    bool set = false;   // and whether it is, here
    Bytes& out = m->cmds;
    const Bytes& c = add.cmds;
    for (size_t p = 0; p < c.size(); p += 1 + size_t(nsbmd::CommandArgs(c, p))) {
        const int n = nsbmd::CommandArgs(c, p);
        const uint8_t op = c[p], kind = op & 0x1F;
        if (n < 0 || p + 1 + size_t(n) > c.size()) return false;
        if (op == 0x00) continue;
        if (kind == 0x06) {  // the other's joints are done: only where it is
            if (op != 0x26 && op != 0x66) return false;
            slot[c[p + 4] & 31u] = now = joint_slot[c[p + 1]];
            set = false;
        } else if (op == 0x02) {
            int j = c[p + 1];
            if (size_t(j) >= from.joints.size()) return false;
            while (figure::DonorJoint(from, size_t(j), on) < 0) j = from.joints[size_t(j)].parent;
            figure::Add(&out, {op, figure::DonorJoint(from, size_t(j), on), c[p + 2]});
        } else if (op == 0x03) {
            now = slot[c[p + 1] & 31u];
            set = false;
            if (now < 0) return false;
        } else if (op == 0x09) {
            Bytes mix = {op, 0, c[p + 2]};
            for (int k = 0; k < c[p + 2]; ++k) {
                const uint8_t* term = &c[p + 3 + 3 * size_t(k)];
                const int from_slot = slot[term[0] & 31u];
                if (from_slot < 0 || 84 * (size_t{term[1]} + 1) > add.binds.size()) return false;
                const auto it = bind.find(term[1]);
                const int entry = it != bind.end() ? it->second : put_bind(&add.binds[84 * size_t{term[1]}]);
                bind[term[1]] = entry;
                figure::Add(&mix, {from_slot, entry, term[2]});
            }
            now = free_slot();
            if (now < 0) return false;
            slot[c[p + 1] & 31u] = now;
            mix[1] = uint8_t(now);
            out.insert(out.end(), mix.begin(), mix.end());
            set = true;
        } else if (kind == 0x04 || kind == 0x05 || kind == 0x0B) {
            if (now < 0) return false;
            if (op == 0x2B && up != add_up) {  // back to the unscaled one, see below
                set = false;
                continue;
            }
            if (!set) figure::Add(&out, {0x03, now});
            set = true;
            if (op == 0x0B && up != add_up) {
                // The mesh's scale is one for the model: another's goes in a
                // matrix of its own.
                Bytes size(84);
                for (size_t k = 0; k < 9; k += 4) {
                    Set32(&size, 4 * k, add_up);
                    Set32(&size, 48 + 4 * k, 4096);
                }
                const int entry = put_bind(size.data()), into = free_slot();
                if (into < 0) return false;
                figure::Add(&out, {0x09, into, 2, now, entry, 0x80, now, entry, 0x80});
                continue;
            }
            if (kind == 0x05) {
                const size_t s = c[p + 1];
                if (s >= add.shapes.size() || moved[s] || !MoveSlots(&add.shapes[s], slot.data()))
                    return false;
                moved[s] = true;
                figure::Add(&out, {op, int(shps + s)});
            } else {
                out.insert(out.end(), c.begin() + p, c.begin() + p + 1 + n);
                if (kind == 0x04) out[out.size() - size_t(n)] = uint8_t(mats + c[p + 1]);
            }
        } else {
            return false;
        }
    }
    if (m->binds.size() / 84 > 64) return false;
    m->top[0x1A] = uint8_t(std::max(most, int(m->top[0x1A])));

    // Its textures after the other's.
    while (m->tex.size() % 16) m->tex.push_back(0);
    while (m->pal.size() % 16) m->pal.push_back(0);
    MoveTextures(&add, uint32_t(m->tex.size()), uint32_t(m->pal.size()));
    m->tex.insert(m->tex.end(), add.tex.begin(), add.tex.end());
    m->pal.insert(m->pal.end(), add.pal.begin(), add.pal.end());
    m->materials.insert(m->materials.end(), add.materials.begin(), add.materials.end());
    m->shapes.insert(m->shapes.end(), add.shapes.begin(), add.shapes.end());
    return true;
}

// Turns and moves all of a model that hangs from a joint, by its root's data (a
// new one, after the joints': `top` keeps its place).
inline bool MoveRoot(Model* m, const figure::Matrix& by) {
    constexpr size_t kInfo = 0x40;
    std::vector<size_t> data;
    if (!nsbmd::InfoData(m->top, kInfo, 4, &data) || data.empty()) return false;
    const size_t at = kInfo + U32(&m->top[data[0]]);
    if (at + 4 > m->top.size()) return false;
    const uint32_t flags = U16(&m->top[at]);
    const auto fx = [&](size_t p) { return int32_t(U32(&m->top[p])) / 4096.0; };
    const auto s16 = [&](size_t p) { return int16_t(U16(&m->top[p])) / 4096.0; };
    figure::Matrix root;
    double scale[3] = {1, 1, 1};
    size_t p = at + 4;
    const size_t turn_size = flags & 8u ? 4 : flags & 2u ? 0 : 16;
    if (p + (flags & 1u ? 0 : 12) + turn_size + (flags & 4u ? 0 : 12) > m->top.size())
        return false;
    if (!(flags & 1u)) {
        for (int k = 0; k < 3; ++k) root.move[k] = fx(p + 4 * size_t(k));
        p += 12;
    }
    if (flags & 8u) {  // packed: a one, and two values for the other four
        const uint32_t one = flags >> 4 & 15u;
        if (one > 8) return false;
        const double a = s16(p), b = s16(p + 2);
        const double four[4] = {a, b, flags & 0x200u ? -b : b, flags & 0x400u ? -a : a};
        for (uint32_t k = 0, n = 0; k < 9; ++k)
            root.turn[k] = k == one ? (flags & 0x100u ? -1.0 : 1.0)
                           : k / 3 == one / 3 || k % 3 == one % 3 ? 0.0 : four[n++];
        p += 4;
    } else if (!(flags & 2u)) {
        root.turn[0] = s16(at + 2);
        for (int k = 1; k < 9; ++k) root.turn[k] = s16(p + 2 * size_t(k - 1));
        p += 16;
    }
    if (!(flags & 4u))
        for (int k = 0; k < 3; ++k) scale[k] = fx(p + 4 * size_t(k));
    const figure::Matrix made = figure::Then(root, by);

    const auto put = [&](double v, int bytes) {
        const uint32_t u = uint32_t(int32_t(std::lround(v * 4096.0)));
        for (int k = 0; k < bytes; ++k) m->top.push_back(uint8_t(u >> (8 * k)));
    };
    Align(&m->top);
    const uint32_t made_at = uint32_t(m->top.size() - kInfo);
    Put16(&m->top, flags & 0xF800u);
    put(made.turn[0], 2);
    for (double v : made.move) put(v, 4);
    for (int k = 1; k < 9; ++k) put(made.turn[k], 2);
    for (double v : scale) put(v, 4);
    for (double v : scale) put(v ? 1.0 / v : 1.0, 4);
    Set32(&m->top, data[0], made_at);
    return true;
}

inline figure::Matrix TurnY(double a) {
    figure::Matrix m;
    m.turn[0] = m.turn[8] = std::cos(a);
    m.turn[2] = -std::sin(a);
    m.turn[6] = std::sin(a);
    return m;
}

// ---- The game's files -------------------------------------------------------

using ReadCartridge = bool (*)(const char* path, const uint8_t** data, uint32_t* size);

class Files {
public:
    explicit Files(ReadCartridge read) {
        ok_ = Gpc2(read, "data/pack_lv5/chara_pd.gp2", &detailed_) &&
              Gpc2(read, "data/pack_lv5/chara_pc.gp2", &field_) && Items(read) && Palettes(read);
    }
    bool ok() const { return ok_; }

    bool Get(const std::string& name, Bytes* out) const {
        const l5::Archive& a = name[0] == 'd' ? detailed_ : field_;
        const auto it = a.members.find(name);
        if (it == a.members.end()) return false;
        const l5::Member& m = it->second;
        if (m.block) return l5::Decompress(a.data, m.offset, out, nullptr);
        out->assign(a.data.begin() + m.offset, a.data.begin() + m.offset + m.size);
        return true;
    }
    bool Has(const std::string& name) const {
        return (name[0] == 'd' ? detailed_ : field_).members.count(name) != 0;
    }

    // An item's model number (0x020DE244), or -1.
    int Number(int item, int female) const {
        const auto it = items_.find(item);
        if (item <= 0 || it == items_.end()) return -1;
        const int own = it->second.number[female], other = it->second.number[!female];
        return own == 999 ? (other == 999 ? -1 : other) : own;
    }
    // How many skin colours its picture has.
    int Tones(int item, int female) const {
        const auto it = items_.find(item);
        return it == items_.end() ? 0 : it->second.tones[female];
    }
    // The same of the bare hands of torso number `n`.
    int HandTones(int n, int female) const {
        const auto it = hands_.find(n);
        return it == hands_.end() ? 0 : it->second[size_t(female)];
    }
    // data/chara/palette.bin: 100 hair {colour, shade} x 10, 101 / 102 / 103
    // skin of 2 / 4 / 8 colours x 8, 104 eyes {colour, shade} x 8.
    uint32_t Colour(int table, size_t i) const {
        const auto it = palettes_.find(table);
        return it == palettes_.end() || i >= it->second.size() ? 0 : it->second[i];
    }

private:
    struct Item {
        int number[2], tones[2];
    };

    static bool Gpc2(ReadCartridge read, const char* path, l5::Archive* a) {
        const uint8_t* d = nullptr;
        uint32_t size = 0;
        if (!read(path, &d, &size)) return false;
        a->data.assign(d, d + size);
        return l5::ReadGpc2(a);
    }

    // prm/itemdt: 32 bytes an item from 12 (u32 s: 0 its second record, 4 the
    // model numbers, 10 bits each, 6 its id), then the second records (bits 15-18
    // and 23-26 the skin colours, in pairs, man's and woman's).
    bool Items(ReadCartridge read) {
        l5::Archive a;
        Bytes d;
        if (!Gpc2(read, "data/prm/itemdt.gp2", &a)) return false;
        for (const auto& [name, m] : a.members) {  // one a language, all alike here
            if (name.compare(0, 6, "itemdt")) continue;
            if (m.block) {
                if (!l5::Decompress(a.data, m.offset, &d, nullptr)) return false;
            } else {
                d.assign(a.data.begin() + m.offset, a.data.begin() + m.offset + m.size);
            }
            break;
        }
        if (d.size() < 12) return false;
        const size_t count = U16(&d[0]), more = U16(&d[2]) & 0x7FFFu;
        if (12 + 32 * (count + more) > d.size()) return false;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* w = &d[12 + 32 * i];
            const uint32_t numbers = U32(w + 16), second = U32(w);
            Item item{{int(numbers & 0x3FFu), int(numbers >> 10 & 0x3FFu)}, {0, 0}};
            if (second < more) {
                const uint32_t v = U32(&d[12 + 32 * count + 32 * second]);
                item.tones[0] = int(2 * (v >> 15 & 15u));
                item.tones[1] = int(2 * (v >> 23 & 15u));
            }
            items_.emplace(int(U16(w + 24)), item);
            if ((numbers >> 20 & 0xFFu) != 'a') continue;
            for (int f = 0; f < 2; ++f) {
                const auto at = hands_.try_emplace(item.number[f], std::array<int, 2>{-1, -1}).first;
                at->second[size_t(f)] = item.tones[f];
            }
        }
        for (auto& [n, t] : hands_)
            for (size_t f = 0; f < 2; ++f)
                if (t[f] < 0) t[f] = t[1 - f];
        return true;
    }

    // u32 count, 12 more bytes, then per table u16 id, u8 values, two bits of
    // type each, and the values (u32) on the next multiple of 4.
    bool Palettes(ReadCartridge read) {
        const uint8_t* d = nullptr;
        uint32_t size = 0;
        if (!read("data/chara/palette.bin", &d, &size) || size < 16) return false;
        size_t p = 16;
        for (uint32_t t = U32(d); t; --t) {
            if (p + 4 > size) return false;
            const int id = U16(d + p);
            const size_t n = d[p + 2];
            p += (3 + (n + 3) / 4 + 3) & ~size_t{3};
            if (p + 4 * n > size) return false;
            for (size_t i = 0; i < n; ++i) palettes_[id].push_back(uint16_t(U32(d + p + 4 * i)));
            p += 4 * n;
        }
        return palettes_.count(103) != 0;
    }

    bool ok_ = false;
    l5::Archive detailed_, field_;
    std::unordered_map<int, Item> items_;
    std::unordered_map<int, std::array<int, 2>> hands_;
    std::unordered_map<int, std::vector<uint16_t>> palettes_;
};

// ---- The parts --------------------------------------------------------------

inline std::string Name(const char* kind, int number, const char* rest = "") {
    char name[24];
    std::snprintf(name, sizeof name, "%s%03d%s", kind, number, rest);
    return name;
}

// The skin of a part with `tones` skin colours, 0 for none. These parts have
// eight, from entry 8 of their first palette, where the field's have as many
// as the item says, and the equipment screen writes only that many: hands and
// feet of 2 or 4 then keep the default skin in the rest and do not match the
// face. All are written here, but for the few gloves and boots whose other
// entries are not the default skin (metal, straps).
inline void Skin(const Files& files, int tones, int skin, Bytes* pal) {
    static constexpr uint16_t kDefault[8] = {0x3EBD, 0x369C, 0x327B, 0x2A3A,
                                             0x2619, 0x21F8, 0x1DD7, 0x2570};
    if (tones <= 0 || pal->size() < 32) return;
    size_t same = 0;
    for (size_t i = 0; i < 8; ++i) same += (U16(&(*pal)[16 + 2 * i]) & 0x7FFFu) == kDefault[i];
    const size_t n = same >= 6 || tones >= 8 ? 8 : tones >= 4 ? 4 : 2;
    const int table = n == 8 ? 103 : n == 4 ? 102 : 101;
    for (size_t i = 0; i < n; ++i)
        Set16(pal, 16 + 2 * i, files.Colour(table, n * size_t(skin) + i));
}

// Brows, eyes and skin, as 0x02099E28.
inline void FaceColours(const Files& files, const Look& look, Bytes* pal) {
    if (pal->size() < 32) return;
    for (size_t i = 0; i < 2; ++i) {
        Set16(pal, 4 + 2 * i, files.Colour(100, 2 * size_t(look.hair_colour) + i));
        Set16(pal, 8 + 2 * i, files.Colour(104, 2 * size_t(look.eyes) + i));
    }
    for (size_t i = 0; i < 8; ++i) Set16(pal, 16 + 2 * i, files.Colour(103, 8 * size_t(look.skin) + i));
}

// What stands for an empty slot.
constexpr int kNoTorso = 1000, kNoLegs = 0x1F41, kNoFeet = 0x3E2, kNoHands = 0x1F4A;

// A part file, taken apart and bound to its textures (or to `picture`'s).
inline bool Load(const Files& files, const std::string& name, uint32_t page, Bytes* file, Model* m,
                 const Bytes* picture = nullptr) {
    Textures t;
    return files.Get(name, file) && TakeApart(*file, page, m) &&
           ReadTextures(picture ? *picture : *file, &t) && Bind(*file, t, picture != nullptr, m);
}

// A body (torso or legs) on the skeleton of `donor`, the field's part it takes
// the place of, with `extra` (hands or feet) in it.
inline bool Body(const Files& files, const std::string& name, int tones, const std::string& extra,
                 int extra_tones, const Look& look, const Bytes& donor, uint32_t page, Model* out) {
    Bytes file, extra_file, fitted;
    Model raw, add;
    if (!Load(files, name, page, &file, &raw) || !Load(files, extra, page, &extra_file, &add) ||
        !figure::Refit(file, donor, &fitted, kWhole) || !TakeApart(fitted, page, out))
        return false;
    out->materials = std::move(raw.materials);
    out->tex = std::move(raw.tex);
    out->pal = std::move(raw.pal);
    Skin(files, tones, look.skin, &out->pal);
    Skin(files, extra_tones, look.skin, &add.pal);
    return Merge(out, file, std::move(add), extra_file, donor);
}

// The names of the hands and feet a character has.
inline std::string HandsName(const Files& files, const Look& look) {
    const int gloves = files.Number(look.items[4], look.female);
    if (gloves >= 0 && files.Has(Name("d_g", gloves, ".nsbmd"))) return Name("d_g", gloves, ".nsbmd");
    const int torso = files.Number(look.items[0] < 0 ? kNoTorso : look.items[0], look.female);
    if (torso >= 0 && files.Has(Name("d_a", torso, ".nsbmd"))) return Name("d_a", torso, ".nsbmd");
    return Name("d_a", files.Number(kNoTorso, look.female), ".nsbmd");
}
inline std::string FeetName(const Files& files, const Look& look) {
    const int boots = files.Number(look.items[5], look.female);
    if (boots >= 0 && files.Has(Name("d_r", boots, ".nsbmd"))) return Name("d_r", boots, ".nsbmd");
    return Name("d_r", 90, ".nsbmd");
}

// The letter of a hair piece: how much of it the head gear leaves (0x02072EA4),
// or 0 for none.
inline char HairLetter(const Files& files, const Look& look) {
    const int head = files.Number(look.items[6], look.female);
    if (head < 0) return 'a';
    if (head / 100 == 3 && !look.female && look.items[3] == 0x2329) return 'f';
    return "bbdcc\0cea\0"[head / 100];
}

// Whether a weapon is drawn with the field's model: a whip's is uncoiled here.
inline bool FieldWeapon(const Files& files, const Look& look, bool field) {
    const int n = files.Number(look.items[7], look.female);
    return field || look.weapon_kind == kWhip || !files.Has(Name("d_w", n, ".nsbmd"));
}

// The model that takes a part's place. `donor`: the field's file of the torso or
// the legs; `field_weapon`: as FieldWeapon says. False with none (the field's
// stays).
inline bool Make(const Files& files, int part, const Look& look, const Bytes& donor,
                 bool field_weapon, uint32_t page, Model* out) {
    Bytes file;
    const int f = look.female;
    const auto worn = [&](int slot, int none) { return look.items[slot] < 0 ? none : look.items[slot]; };
    switch (part) {
        case kTorso: {
            const int item = worn(0, kNoTorso);
            const int n = files.Number(item, f) + (item == kNoTorso ? look.underwear : 0);
            const std::string hands = HandsName(files, look);
            const int tones = hands[2] == 'g' ? files.Tones(look.items[4], f)
                                              : files.HandTones(std::atoi(hands.c_str() + 3), f);
            return Body(files, Name("d_b", n, ".nsbmd"), files.Tones(item, f), hands, tones, look,
                        donor, page, out);
        }
        case kLegs: {
            const int item = worn(1, kNoLegs), feet = worn(5, kNoFeet);
            return Body(files, Name("d_p", files.Number(item, f), ".nsbmd"), files.Tones(item, f),
                        FeetName(files, look), files.Tones(feet, f), look, donor, page, out);
        }
        case kFace:
            if (!Load(files, Name("d_f", files.Number(look.items[2], f), ".nsbmd"), page, &file, out))
                return false;
            FaceColours(files, look, &out->pal);
            return true;
        case kHair: {
            const char letter[8] = {HairLetter(files, look), '.', 'n', 's', 'b', 'm', 'd', 0};
            const int n = files.Number(look.items[3], f);
            Bytes picture;
            for (int c = look.hair_colour; c >= 0; --c)  // some styles have one colour
                if (n >= 0 && files.Get(Name("d_h", n + c, "a.nsbtx"), &picture)) break;
            return letter[0] && !picture.empty() &&
                   Load(files, Name("d_h", n, letter), page, &file, out, &picture);
        }
        case kHead:
            if (!Load(files, Name("d_m", files.Number(look.items[6], f), ".nsbmd"), page, &file, out))
                return false;
            Skin(files, files.Tones(look.items[6], f), look.skin, &out->pal);
            return true;
        case kWeapon: {
            const char* kind = field_weapon ? "p_w" : "d_w";
            if (!Load(files, Name(kind, files.Number(look.items[7], f), ".nsbmd"), page, &file, out))
                return false;
            if (field_weapon) return true;
            if (look.weapon_kind == kBow) {
                figure::Matrix half;
                half.turn[0] = half.turn[4] = -1.0;
                return MoveRoot(out, half);
            }
            // Made lying along the arm.
            if (look.weapon_kind == kSpear || look.weapon_kind == kStave)
                return MoveRoot(out, TurnY(0.66));
            return true;
        }
        case kShield: {
            // From the arm to weaponL, 3.75 out; the game puts shields 1 out.
            figure::Matrix hand;
            hand.move[0] = 3.75 - 1.0;
            hand.move[1] = -0.75;
            return Load(files, Name("d_s", files.Number(look.items[8], f), ".nsbmd"), page, &file, out) &&
                   MoveRoot(out, hand);
        }
        default: return false;
    }
}

// Where a weapon goes on the joint it hangs from: the field's place `at` for
// these models' hands. The palm is where the equipment screen has it, but a
// spear or a stave is held where the field does.
inline void WeaponPlace(const Look& look, bool field_weapon, bool on_arm, bool left, double* at) {
    const bool lying = look.weapon_kind == kSpear || look.weapon_kind == kStave;
    if (!field_weapon && on_arm && !lying) {
        if (at[0] == 0.0 && at[1] == 0.0 && at[2] == 0.0) return;  // claws
        at[0] = left ? 3.75 : -3.75;
        at[1] = -0.75;
        at[2] = 0.0;
    } else if (field_weapon || on_arm) {
        for (int k = 0; k < 3; ++k) at[k] *= kRise;
    }
}

}  // namespace detailed
