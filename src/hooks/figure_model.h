// figure_model.h — puts a story character's model on a player character's
// skeleton (used by outfit_figures.cpp), or an equipment screen part on the
// field's (detailed_parts.h).
//
// Both are the same kind of figure (root, waist, chest, arms, head, legs),
// but a character's animations address the joints by index, and its models
// have more of them: the field's 14 (one named after the model, `usiro` on the
// back), the equipment screen's 21 (three per limb, `weaponL` / `weaponR`,
// `manto1`, `skirt`), against a story character's 12 or 14. Every clip also
// holds the joints' distances, so it would pull another figure's limbs to its
// own.
//
// So the new model has the joints of the model it replaces (the donor:
// names, order, rest pose) and draws the figure's mesh. Its render commands
// are the figure's, with each joint command naming the donor's joint. A clip
// sets a joint's whole turn, and the limbs lie along the same axes in both, so
// the turns fit the figure as they are, whatever its own rest pose (some have
// bent arms and knees there). The distances are made the figure's: a joint's
// command starts from its parent's matrix moved by the difference (a blend
// command, NODEMIX, of one matrix with itself, half and half, times an entry
// of the inverse bind table; ours are appended to the figure's own). The
// waist's height is the clip's times the ratio of the two at rest: a short
// character stands, crouches and lies on the ground as the donor does.
//
// The mesh is drawn at `size`, applied after each joint: as big as the donor,
// for a figure as tall or taller, or at the donor's scale for a short one. The
// joints' own matrices stay unscaled, in a matrix stack slot of their own,
// where others hang from them (children, and the hands the game puts weapons
// in). The root's is not kept apart: no figure draws with it.
//
// The donor's joints the figure lacks use their nearest ancestor's matrix, but
// for the equipment screen's weapon joints, which are computed.
//
// The other way round, an equipment screen part is drawn on the field's
// skeleton at its own size (`whole`), a fifth taller. Its joints the field has
// no turn for (hands, feet, weapons, skirt) stay still on their parent.
#pragma once

#include <algorithm>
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
    double local[3] = {};             // place from its parent
    double scale = 1.0;               // its own size, even; its parents' too once read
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

// Joints, their places from their parents, and the parents. A joint may have an
// even size of its own.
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
        if (!(flags & 4u)) {  // scaled: after the place and the turn
            const size_t at = j.at + 4 + (flags & 1u ? 0 : 12) + (flags & 8u ? 4 : flags & 2u ? 0 : 16);
            if (at + 12 > d.size() || U32(&d[at]) != U32(&d[at + 4]) || U32(&d[at]) != U32(&d[at + 8]))
                return false;
            j.scale = int32_t(U32(&d[at])) / 4096.0;
        }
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
            s->joints[i].parent = int(up);
        }
        p += 1 + n;
    }
    // Places and sizes as they end up: two cuirasses have a root and a waist
    // whose sizes cancel out.
    for (size_t i = 1; i < s->joints.size(); ++i) {
        Joint& j = s->joints[i];
        const double up = s->joints[size_t(j.parent)].scale;
        for (double& v : j.local) v *= up;
        j.scale *= up;
    }
    return true;
}

inline void Add(Bytes* out, std::initializer_list<int> bytes) {
    for (int b : bytes) out->push_back(uint8_t(b));
}

// The donor's joint for a figure's: by name, but for the one each model names
// after itself, and the equipment screen's own names. -1 with none.
inline int DonorJoint(const Skeleton& f, size_t i, const Skeleton& d) {
    const std::string& name = f.joints[i].name;
    if (i == 1 && f.joints[1].parent == 0 && name != "waist")
        return d.joints.size() > 1 && d.joints[1].parent == 0 && d.joints[1].name != "waist" ? 1 : -1;
    if (f.Find("arm3L") >= 0 && d.Find("arm3L") < 0) {  // the equipment screen's, on the field's
        static const char* const kBack[][2] = {
            {"arm1L", "arm0L"}, {"arm2L", "arm1L"}, {"arm1R", "arm0R"}, {"arm2R", "arm1R"},
            {"leg1L", "leg0L"}, {"leg2L", "leg1L"}, {"leg1R", "leg0R"}, {"leg2R", "leg1R"},
            {"manto1", "usiro"}, {"root", "root"}, {"waist", "waist"}, {"chest", "chest"}, {"head", "head"},
        };
        for (const auto& m : kBack)
            if (name == m[0]) return d.Find(m[1]);
        return -1;
    }
    if (d.Find("arm3L") < 0) return d.Find(name);
    static const char* const kMap[][2] = {
        {"arm0L", "arm1L"}, {"arm1L", "arm2L"}, {"arm0R", "arm1R"}, {"arm1R", "arm2R"},
        {"leg0L", "leg1L"}, {"leg1L", "leg2L"}, {"leg0R", "leg1R"}, {"leg1R", "leg2R"},
        {"usiro", "manto1"},
    };
    for (const auto& m : kMap)
        if (name == m[0]) return d.Find(m[1]);
    return d.Find(name);
}

// The waist height of the characters' own field models: a figure's scale is
// the donor's against it.
constexpr double kWaist = 8.992;

// An entry of the inverse bind table: a scale, then a move.
struct Fit {
    double size, move[3];
};

// `fig` (an NSBMD) on `donor`'s skeleton. False if they are not such models.
// `whole`: 0, or the size to draw all of it at, from the root down (its joints'
// matrices too, so what hangs from them follows).
inline bool Refit(const Bytes& fig, const Bytes& donor, Bytes* out, double whole = 0.0) {
    Skeleton f, d;
    if (!ReadSkeleton(fig, &f) || !ReadSkeleton(donor, &d)) return false;
    const size_t fb = f.base, db = d.base;
    const uint32_t sbc = U32(&fig[fb + 4]), mat = U32(&fig[fb + 8]), shp = U32(&fig[fb + 12]),
                   evp = U32(&fig[fb + 16]);
    const uint32_t donor_sbc = U32(&donor[db + 4]);
    const size_t count = f.joints.size(), tex = nsbmd::Section(fig, "TEX0");
    if (!(sbc < mat && mat < shp && shp < evp) || fb + evp > fig.size() ||
        donor_sbc < 0x40 || db + donor_sbc > donor.size() || fig[fb + 0x15] != donor[db + 0x15])
        return false;

    // A model that blends nothing has no inverse bind table.
    const size_t binds = U32(&fig[fb]) > evp ? (U32(&fig[fb]) - evp) / 84 : 0;
    if (fb + evp + 84 * binds > fig.size()) return false;

    std::vector<int> to(count);
    std::vector<bool> parent(count);
    for (size_t i = 1; i < count; ++i) parent[f.joints[i].parent] = true;
    for (size_t i = 0; i < count; ++i) {
        to[i] = DonorJoint(f, i, d);
        if (i > 1 && to[i] >= 0 && std::fabs(f.joints[i].scale - 1.0) > 2e-3) return false;
        if ((to[i] < 0 && parent[i] && !whole) || f.joints[i].slot >= 31) return false;
    }
    const int waist = f.Find("waist");
    if (waist < 0 || f.joints[waist].local[1] <= 0.0) return false;
    const double fig_waist = f.joints[waist].local[1], donor_waist = d.joints[to[waist]].local[1];
    if (donor_waist <= 0.0) return false;
    const double size = whole ? 1.0 : std::min(donor_waist / kWaist, donor_waist / fig_waist);
    const double height = size * fig_waist / donor_waist;  // of the waist, to the donor's

    // The plain matrices' slots, after the figure's own.
    const bool sized = std::fabs(size - 1.0) > 1e-3;
    int next = fig[fb + 0x1A];
    std::vector<int> plain(count);
    for (size_t i = 0; i < count; ++i) {
        const std::string& n = f.joints[i].name;
        const bool kept = sized && i && (parent[i] || n == "arm1L" || n == "arm1R");
        plain[i] = kept ? next++ : f.joints[i].slot;
    }

    Bytes cmds;
    std::vector<Fit> fits;
    // to = the fit, then from. Always an entry of its own: the game works each
    // out once a draw (0x020B5768), also when `from` is another matrix.
    const auto mix = [&](int into, const Fit& fit, int from) {
        const int entry = int(binds + fits.size());
        fits.push_back(fit);
        Add(&cmds, {0x09, into, 2, from, entry, 0x80, from, entry, 0x80});
    };
    size_t p = fb + sbc;
    for (; p < fb + mat && fig[p] != 0x01; p += 1 + nsbmd::CommandArgs(fig, p)) {
        const int n = nsbmd::CommandArgs(fig, p);
        if (n < 0 || p + 1 + n > fb + mat) return false;
        const uint8_t op = fig[p];
        if (op == 0x02) {  // visibility
            if (fig[p + 1] >= count) return false;
            int j = fig[p + 1];
            while (to[j] < 0) j = f.joints[j].parent;
            Add(&cmds, {op, to[j], fig[p + 2]});
        } else if (op == 0x26 || op == 0x66) {  // joint, kept in a slot
            const size_t i = fig[p + 1];
            const size_t up = fig[p + 2];
            const int slot = fig[p + 4];
            const Joint& j = f.joints[i];
            if (!i) {
                Add(&cmds, {0x26, to[i], to[up], fig[p + 3], slot});
                if (whole && std::fabs(whole - 1.0) > 1e-3) mix(slot, {whole, {}}, slot);
                continue;
            }
            if (to[i] < 0) {  // still, on its parent
                mix(slot, {size, {size * j.local[0], size * j.local[1], size * j.local[2]}},
                    plain[up]);
                continue;
            }
            const Joint& u = d.joints[to[i]];
            if (u.parent != to[up]) return false;
            int from = plain[up];
            if (int(i) == waist) {
                if (std::fabs(height - 1.0) > 1e-3) {
                    mix(slot, {height, {}}, from);
                    from = slot;
                }
            } else {
                Fit move = {1.0, {}};
                double most = 0.0;
                for (int k = 0; k < 3; ++k) {
                    move.move[k] = size * j.local[k] - u.local[k];
                    most = std::max(most, std::fabs(move.move[k]));
                }
                if (most > 1e-3) {
                    mix(slot, move, from);
                    from = slot;
                }
            }
            Add(&cmds, {0x66, to[i], to[up], fig[p + 3], plain[i], from});
            if (int(i) == waist && from == slot) mix(plain[i], {1.0 / height, {}}, plain[i]);
            if (sized) mix(slot, {size, {}}, plain[i]);
        } else if ((op & 0x1F) >= 0x06 && (op & 0x1F) <= 0x08) {
            return false;  // joints of no slot, billboards: no figure so far
        } else {
            cmds.insert(cmds.end(), fig.begin() + p, fig.begin() + p + 1 + n);
        }
    }

    // Every donor joint's slot: its figure joint's plain matrix, else its
    // nearest ancestor's.
    std::vector<int> slots(d.joints.size(), -1);
    for (size_t i = 0; i < count; ++i)
        if (to[i] >= 0) slots[to[i]] = plain[i];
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
    if (next > 31 || binds + fits.size() > 64) return false;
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
    out->insert(out->end(), fig.begin() + fb + mat, fig.begin() + fb + evp + 84 * binds);
    for (const Fit& fit : fits) {
        const auto fx = [&](double v) {
            const uint32_t u = uint32_t(int32_t(std::lround(v * 4096.0)));
            for (int k = 0; k < 4; ++k) out->push_back(uint8_t(u >> (8 * k)));
        };
        for (int k = 0; k < 9; ++k) fx(k % 4 ? 0.0 : fit.size);
        for (double v : fit.move) fx(v);
        for (int k = 0; k < 9; ++k) fx(k % 4 ? 0.0 : 1.0);  // normals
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

// A turn, then a move; row vectors, as the DS: v * turn + move.
struct Matrix {
    double turn[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    double move[3] = {};
};

// a, then b.
inline Matrix Then(const Matrix& a, const Matrix& b) {
    Matrix out;
    for (int c = 0; c < 3; ++c) {
        out.move[c] = b.move[c];
        for (int m = 0; m < 3; ++m) out.move[c] += a.move[m] * b.turn[3 * m + c];
        for (int r = 0; r < 3; ++r) {
            out.turn[3 * r + c] = 0.0;
            for (int m = 0; m < 3; ++m) out.turn[3 * r + c] += a.turn[3 * r + m] * b.turn[3 * m + c];
        }
    }
    return out;
}

// How far a joint of a refitted model is from where the same pose has it on
// the donor (`pose`: each joint's own matrix), in the character's space.
// Only the turns are the same in both, so weapons that move by clips of
// their own, made for the donor, need it.
// `rise`: how much taller than the donor it stands; the donor's place is taken
// that much further from the root.
inline bool JointOffset(const Bytes& d, const std::vector<Matrix>& pose, const char* name,
                        double* out, double rise = 1.0) {
    Skeleton s;
    if (!ReadSkeleton(d, &s) || pose.size() < s.joints.size()) return false;
    const int joint = s.Find(name);
    if (joint < 0 || s.joints[joint].slot >= 31) return false;
    const size_t binds = s.base + U32(&d[s.base + 16]);
    Matrix stack[32], current;
    std::vector<Matrix> donor(s.joints.size());
    for (size_t p = s.base + U32(&d[s.base + 4]); p < d.size() && d[p] != 0x01;) {
        const int n = nsbmd::CommandArgs(d, p);
        if (n < 0 || p + 1 + n >= d.size()) return false;
        const uint8_t op = d[p];
        if ((op & 0x1F) == 0x06) {  // ReadSkeleton checked the joints
            const size_t i = d[p + 1], up = d[p + 2];
            donor[i] = i ? Then(pose[i], donor[up]) : pose[i];
            if (op == 0x46) current = stack[d[p + 4] & 31];
            if (op == 0x66) current = stack[d[p + 5] & 31];
            current = Then(pose[i], current);
            if (op & 0x20) stack[d[p + 4] & 31] = current;
        } else if (op == 0x03) {
            current = stack[d[p + 1] & 31];
        } else if (op == 0x09) {
            Matrix sum;
            for (double& v : sum.turn) v = 0.0;
            for (int k = 0; k < d[p + 2]; ++k) {
                const uint8_t* term = &d[p + 3 + 3 * k];
                const size_t at = binds + 84 * size_t{term[1]};
                if (at + 48 > d.size()) return false;
                Matrix bind;
                for (int v = 0; v < 12; ++v)
                    (v < 9 ? bind.turn[v] : bind.move[v - 9]) = int32_t(U32(&d[at + 4 * v])) / 4096.0;
                const Matrix m = Then(bind, stack[term[0] & 31]);
                for (int v = 0; v < 9; ++v) sum.turn[v] += m.turn[v] * term[2] / 256.0;
                for (int v = 0; v < 3; ++v) sum.move[v] += m.move[v] * term[2] / 256.0;
            }
            stack[d[p + 1] & 31] = current = sum;
        }
        p += 1 + n;
    }
    for (int k = 0; k < 3; ++k)
        out[k] = stack[s.joints[joint].slot].move[k] - rise * donor[joint].move[k];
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
