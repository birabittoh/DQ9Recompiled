// figure_model.h — puts a story character's model on a player character's
// skeleton (used by outfit_figures.cpp).
//
// Both are the same kind of figure (root, waist, chest, arms, head, legs),
// but a character's animations address the joints by index, and its models
// have more of them: the field's 14 (one named after the model, `usiro` on the
// back), the equipment screen's 21 (three per limb, `weaponL` / `weaponR`,
// `manto1`, `skirt`), against a story character's 12. Every clip also holds the
// joints' distances, so it would pull another figure's limbs to its own.
//
// So the new model has the joints of the model it replaces (the donor:
// names, order, rest pose) and draws the figure's mesh. Its render commands
// are the figure's, with each joint command naming the donor's joint. That
// joint's matrix M is then turned into M * C, C moving the figure's joint, at
// the donor's size, to where it is from the donor's joint at rest: the mesh
// keeps its own proportions and moves with the donor's joints. The product is
// a blend command (NODEMIX) of one matrix with itself, half and half, times
// an entry of the inverse bind table; the C are appended to the figure's own
// entries. Those stay as they are: a skinned vertex, too, is taken by C from
// the figure's joint to the donor's. C = the figure's joint at rest, sized,
// then the donor's joint at rest undone (its turn too: the equipment screen's
// knees are bent). The figure's own joints must be unturned at rest.
//
// Joints that others hang from (children, and the hands the game puts weapons
// in) also keep the plain M, in a matrix stack slot of their own. The joints
// the figure lacks use their nearest ancestor's, but for the equipment
// screen's weapon joints, which are computed.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "nsbmd.h"

namespace figure {

using nsbmd::Bytes;
using nsbmd::U16;
using nsbmd::U32;

struct Joint {
    std::string name;
    size_t at = 0;                    // its data, in the file
    int parent = 0;
    double local[3] = {}, rest[3] = {};  // place from its parent; in the model
    // Turn from its parent; in the model. Row vectors, as the DS: v * turn.
    double local_turn[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    double turn[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    int slot = 31;                    // its matrix stack slot (31: none)
};

struct Skeleton {
    size_t base = 0;  // the model
    std::vector<Joint> joints;
    int Find(const std::string& name) const {
        for (size_t i = 0; i < joints.size(); ++i)
            if (joints[i].name == name) return int(i);
        return -1;
    }
};

// A joint's rotation: nine values, or a pivot (one +-1 and two values).
inline bool ReadTurn(const Bytes& d, size_t at, uint32_t flags, double* turn) {
    const auto fx = [&](size_t p) { return int16_t(U16(&d[p])) / 4096.0; };
    const size_t rest = at + ((flags & 1u) ? 4 : 16);  // after the place
    if (rest + 16 > d.size()) return false;
    if (!(flags & 8u)) {
        turn[0] = fx(at + 2);
        for (int k = 0; k < 8; ++k) turn[k + 1] = fx(rest + 2 * k);
        return true;
    }
    const uint32_t pivot = (flags >> 4) & 15u;
    if (pivot > 8) return false;
    const double a = fx(rest), b = fx(rest + 2);
    const double four[4] = {a, b, (flags & 0x200u) ? -b : b, (flags & 0x400u) ? -a : a};
    int k = 0;
    for (uint32_t i = 0; i < 9; ++i) {
        if (i == pivot) turn[i] = (flags & 0x100u) ? -1.0 : 1.0;
        else if (i / 3 == pivot / 3 || i % 3 == pivot % 3) turn[i] = 0.0;
        else turn[i] = four[k++];
    }
    return true;
}

// Joints, places, turns and parents. Only unscaled rest poses, as all the
// characters have.
inline bool ReadSkeleton(const Bytes& d, Skeleton* s) {
    s->base = nsbmd::FirstModel(d);
    if (!s->base) return false;
    const size_t info = s->base + 0x40;
    std::vector<std::string> names;
    std::vector<size_t> data;
    if (!nsbmd::InfoNames(d, info, &names) || !nsbmd::InfoData(d, info, 4, &data)) return false;
    if (names.size() != d[s->base + 0x17]) return false;
    s->joints.assign(names.size(), Joint{});
    for (size_t i = 0; i < names.size(); ++i) {
        Joint& j = s->joints[i];
        j.name = names[i];
        j.at = info + U32(&d[data[i]]);
        if (j.at + 16 > d.size()) return false;
        const uint32_t flags = U16(&d[j.at]);
        if (!(flags & 4u)) return false;  // scaled
        if (!(flags & 2u) && !ReadTurn(d, j.at, flags, j.local_turn)) return false;
        j.slot = int(flags >> 11);
        if (!(flags & 1u))
            for (int k = 0; k < 3; ++k)
                j.local[k] = int32_t(U32(&d[j.at + 4 + 4 * k])) / 4096.0;
    }
    size_t p = s->base + U32(&d[s->base + 4]);
    while (p < d.size() && d[p] != 0x01) {
        const int n = nsbmd::CommandArgs(d, p);
        if (n < 0 || p + 1 + n >= d.size()) return false;
        if ((d[p] & 0x1F) == 0x06) {
            const size_t i = d[p + 1], up = d[p + 2];
            if (i >= names.size() || up >= names.size() || (i && up >= i)) return false;
            Joint& j = s->joints[i];
            const Joint root, &u = i ? s->joints[up] : root;
            j.parent = int(up);
            for (int c = 0; c < 3; ++c) {
                j.rest[c] = u.rest[c];
                for (int m = 0; m < 3; ++m) j.rest[c] += j.local[m] * u.turn[3 * m + c];
                for (int l = 0; l < 3; ++l) {
                    j.turn[3 * l + c] = 0.0;
                    for (int m = 0; m < 3; ++m)
                        j.turn[3 * l + c] += j.local_turn[3 * l + m] * u.turn[3 * m + c];
                }
            }
        }
        p += 1 + n;
    }
    return true;
}

inline void Add(Bytes* out, std::initializer_list<int> bytes) {
    for (int b : bytes) out->push_back(uint8_t(b));
}

// The donor's name for a figure's joint.
inline std::string DonorName(const std::string& name, bool screen) {
    if (!screen) return name;
    static const char* const kMap[][2] = {
        {"arm0L", "arm1L"}, {"arm1L", "arm2L"}, {"arm0R", "arm1R"}, {"arm1R", "arm2R"},
        {"leg0L", "leg1L"}, {"leg1L", "leg2L"}, {"leg0R", "leg1R"}, {"leg1R", "leg2R"},
    };
    for (const auto& m : kMap)
        if (name == m[0]) return m[1];
    return name;
}

// `fig` (an NSBMD) on `donor`'s skeleton. False if they are not such models.
inline bool Refit(const Bytes& fig, const Bytes& donor, Bytes* out) {
    Skeleton f, d;
    if (!ReadSkeleton(fig, &f) || !ReadSkeleton(donor, &d)) return false;
    const size_t fb = f.base, db = d.base;
    const uint32_t sbc = U32(&fig[fb + 4]), mat = U32(&fig[fb + 8]), shp = U32(&fig[fb + 12]),
                   evp = U32(&fig[fb + 16]);
    const uint32_t donor_sbc = U32(&donor[db + 4]);
    const size_t count = f.joints.size(), tex = nsbmd::Section(fig, "TEX0");
    if (!(sbc < mat && mat < shp && shp < evp) || fb + evp + 84 * count > fig.size() ||
        donor_sbc < 0x40 || db + donor_sbc > donor.size() || fig[fb + 0x15] != donor[db + 0x15])
        return false;

    const bool screen = d.Find("arm3L") >= 0;
    std::vector<int> to(count);
    for (size_t i = 0; i < count; ++i) {
        to[i] = d.Find(DonorName(f.joints[i].name, screen));
        if (to[i] < 0 || f.joints[i].slot >= 31) return false;
    }
    const int waist = f.Find("waist");
    for (const Joint& j : f.joints)
        for (int k = 0; k < 9; ++k)
            if (std::fabs(j.turn[k] - (k % 4 ? 0.0 : 1.0)) > 1e-3) return false;
    if (waist < 0 || f.joints[waist].rest[1] <= 0.0) return false;
    const double size = d.joints[to[waist]].rest[1] / f.joints[waist].rest[1];

    // The plain matrices' slots, after the figure's own.
    int next = fig[fb + 0x1A];
    std::vector<int> plain(count, -1);
    for (size_t i = 0; i < count; ++i) {
        const std::string& n = f.joints[i].name;
        bool needed = n == "arm1L" || n == "arm1R";
        for (size_t c = 1; c < count; ++c) needed |= f.joints[c].parent == int(i);
        if (needed) plain[i] = next++;
    }

    Bytes cmds;
    size_t p = fb + sbc;
    for (; p < fb + mat && fig[p] != 0x01; p += 1 + nsbmd::CommandArgs(fig, p)) {
        const int n = nsbmd::CommandArgs(fig, p);
        if (n < 0 || p + 1 + n > fb + mat) return false;
        const uint8_t op = fig[p];
        if (op == 0x02) {  // visibility
            if (fig[p + 1] >= count) return false;
            Add(&cmds, {op, to[fig[p + 1]], fig[p + 2]});
        } else if (op == 0x26 || op == 0x66) {  // joint, kept in a slot
            const size_t i = fig[p + 1], up = fig[p + 2];
            const int slot = fig[p + 4], mine = plain[i] >= 0 ? plain[i] : slot;
            if (d.joints[to[i]].parent != to[up]) return false;
            if (i) Add(&cmds, {0x66, to[i], to[up], fig[p + 3], mine, plain[up]});
            else Add(&cmds, {0x26, to[i], to[up], fig[p + 3], mine});
            const int fit = int(count + i);
            Add(&cmds, {0x09, slot, 2, mine, fit, 0x80, mine, fit, 0x80});
        } else if ((op & 0x1F) >= 0x06 && (op & 0x1F) <= 0x08) {
            return false;  // joints of no slot, billboards: no figure so far
        } else {
            cmds.insert(cmds.end(), fig.begin() + p, fig.begin() + p + 1 + n);
        }
    }

    // Every donor joint's slot: the plain matrix of its own, else its
    // figure joint's, else its nearest ancestor's.
    std::vector<int> slots(d.joints.size(), -1);
    for (size_t i = 0; i < count; ++i)
        slots[to[i]] = plain[i] >= 0 ? plain[i] : f.joints[i].slot;
    for (size_t j = 0; j < slots.size(); ++j) {
        if (slots[j] >= 0) continue;
        const int up = d.joints[j].parent;
        if (d.joints[j].name.compare(0, 6, "weapon") == 0) {
            // weaponL / weaponR, from arm3L / arm3R, from arm2L / arm2R.
            const int arm = d.joints[up].parent;
            Add(&cmds, {0x46, up, arm, 0, slots[arm]});
            Add(&cmds, {0x26, int(j), up, 0, next});
            slots[j] = next++;
        } else {
            slots[j] = slots[up];
        }
    }
    if (next > 31) return false;
    cmds.push_back(0x01);
    while (cmds.size() % 4) cmds.push_back(0);

    // The file: the figure's header, the donor's joints, the commands, the
    // figure's materials, shapes and binds, the fits, the figure's textures.
    out->assign(fig.begin(), fig.begin() + fb + 0x40);
    out->insert(out->end(), donor.begin() + db + 0x40, donor.begin() + db + donor_sbc);
    while ((out->size() - fb) % 4) out->push_back(0);
    const uint32_t new_sbc = uint32_t(out->size() - fb);
    out->insert(out->end(), cmds.begin(), cmds.end());
    const uint32_t shift = uint32_t(out->size() - fb) - mat;
    out->insert(out->end(), fig.begin() + fb + mat, fig.begin() + fb + evp + 84 * count);
    for (size_t i = 0; i < count; ++i) {
        const Joint &j = f.joints[i], &u = d.joints[to[i]];
        const auto fx = [&](double v) {
            const uint32_t u = uint32_t(int32_t(std::lround(v * 4096.0)));
            for (int k = 0; k < 4; ++k) out->push_back(uint8_t(u >> (8 * k)));
        };
        for (int l = 0; l < 3; ++l)
            for (int c = 0; c < 3; ++c) fx(size * u.turn[3 * c + l]);
        for (int c = 0; c < 3; ++c) {
            double v = 0.0;
            for (int m = 0; m < 3; ++m) v += (size * j.rest[m] - u.rest[m]) * u.turn[3 * c + m];
            fx(v);
        }
        for (int l = 0; l < 3; ++l)
            for (int c = 0; c < 3; ++c) fx(u.turn[3 * c + l]);  // normals
    }
    nsbmd::Set32(out, fb, uint32_t(out->size() - fb));
    nsbmd::Set32(out, fb + 4, new_sbc);
    nsbmd::Set32(out, fb + 8, mat + shift);
    nsbmd::Set32(out, fb + 12, shp + shift);
    nsbmd::Set32(out, fb + 16, evp + shift);
    (*out)[fb + 0x17] = donor[db + 0x17];
    (*out)[fb + 0x1A] = uint8_t(next);
    // The bounding box stays the donor's: the game measures characters by it.
    for (size_t k = 0x2C; k < 0x40; ++k) (*out)[fb + k] = donor[db + k];
    for (size_t j = 0; j < slots.size(); ++j) {
        const size_t at = d.joints[j].at - db + fb;
        nsbmd::Set16(out, at, (U16(&(*out)[at]) & 0x07FFu) | uint32_t(slots[j]) << 11);
    }
    const size_t mdl = nsbmd::Section(fig, "MDL0");
    nsbmd::Set32(out, mdl + 4, uint32_t(out->size() - mdl));
    if (tex) {
        const uint32_t at = uint32_t(out->size());
        out->insert(out->end(), fig.begin() + tex, fig.end());
        for (size_t i = 0; i < U16(&fig[0x0E]); ++i)
            if (U32(&fig[0x10 + 4 * i]) == tex) nsbmd::Set32(out, 0x10 + 4 * i, at);
    }
    nsbmd::Set32(out, 8, uint32_t(out->size()));
    return true;
}

// The offsets of a model's draw commands (shape command, two bytes each):
// zeroed, the model draws nothing.
inline std::vector<size_t> DrawCommands(const Bytes& d) {
    std::vector<size_t> out;
    const size_t base = nsbmd::FirstModel(d);
    if (!base) return out;
    for (size_t p = base + U32(&d[base + 4]); p < d.size() && d[p] != 0x01;) {
        const int n = nsbmd::CommandArgs(d, p);
        if (n < 0 || p + 1 + n >= d.size()) break;
        if (d[p] == 0x05) out.push_back(p);
        p += 1 + n;
    }
    return out;
}

}  // namespace figure
