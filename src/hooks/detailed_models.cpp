// Detailed models (Quality of life > Detailed models, [title]
// detailed_models in settings.toml, off by default): the monsters walking
// about the field use their battle models, which have about half again as
// many polygons and twice the texture size, instead of their field ones. The
// party's side of it is in detailed_characters.cpp.
// See config/hooks/dq9_arm9_ov017.toml for the guest code.
//
// Each monster has two files in data/pack_lv5/enemy.gp2: <code>.mon for
// battle and <code>_f.mon for the field (289 of the 312 models). Both are
// NARCs holding a .cchr, an LZ10-compressed NARC with the model
// (<name>.nsbmd), its .bcfg and the animations. The field's has stand,
// run, attack0a and appear; the battle's often lacks run, appear or
// attack0a. Here the field .cchr keeps its members but takes the battle
// model, so the field animations drive it. That needs the same skeleton:
// the animations address the joints by index, so the two models must have
// the same joints in the same order. 269 of the 289 do, give or take the
// joints named after the model (SameJoint), and 12 more but for some
// joints' names (kRenamedJoints). 4 have their mesh on two such joints, not
// one (the sanguinis, z053a): nsbmd::FoldJoints. The rockbombs' have the same
// names but hang their mesh from other joints: they take the battle file's
// clips too (kOwnClips). The others stay as they are, as
// do the few whose battle model is drawn at another size (kOtherSize). The bosses'
// battle and field models are the same.
//
// Memory. The field's loader (ov17 0x021A28A8) reads each of the map's
// monsters' <code>_f.mon into a buffer, finds the .cchr in it (0x0207551C)
// and decompresses it into the monster heap (0x02075664, field+4412), which
// gets whatever the map left over; the rest goes on to the wings
// (0x021C1E6C). The model is then used in place. So that the bigger model
// takes nothing from that heap, the rebuilt .cchr goes to title RAM (the
// region above the inn guests', inn_guests.cpp): one map's monsters at a
// time, from the start again with each map's load.
//
// Textures. The field's texture VRAM has too little room left for the
// battle textures, so they go to texture page 31 instead (runner gpu3d.h:
// a polygon whose POLYGON_ATTR carries the page reads that page's bytes in
// place of VRAM), shared by the map's detailed monsters. The model setup
// (0x0207E45C) takes texture and palette VRAM for the sizes in TEX0 (+0x0C,
// +0x30), keeps the keys, binds every material to key + the texture's
// offset in the TEX0 dictionary (0x020B2FAC, 0x020B3320) and queues the
// upload. Here TEX0 says 0 bytes, so nothing is taken or uploaded and the
// keys are 0; the dictionary offsets are moved to where the monster's
// bytes sit in the page, and every material's POLYGON_ATTR and its mask
// (resource +12 / +16, which 0x020B45F0 merges as attr & mask) carry the
// page.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "detailed_characters.h"
#include "gpu3d.h"
#include "io.h"
#include "l5_archive.h"
#include "nsbmd.h"
#include "title_hooks.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kDetailedModels = {
    "detailed_models",
    "Detailed models",
    "The party, and monsters in the field, use more detailed models.",
    0, 1, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    0,
};

const int kDetailedModelsId = nds_title_setting_register(&kDetailedModels);

using l5::Bytes;
using l5::U16;
using l5::U32;
using nsbmd::InfoNames;
using nsbmd::Model;
using nsbmd::Section;

constexpr const char* kArchive = "data/pack_lv5/enemy.gp2";

// Battle models drawn at another size than the field's (the field
// animations would not fit them): z005 (0.4 times), z026 (0.85).
constexpr const char* kOtherSize[] = {"z005", "z026"};

// Models whose joints are the same as the field model's but for some names
// (same count, same parents, rest positions within 0.3 of the model's
// size): octagoon, slime knight, firespirit, boogie manguini, claw hammer,
// the gruffons, gem jamboree, the leafy larrikins.
constexpr const char* kRenamedJoints[] = {
    "b003b", "z003a", "z011a", "z062c", "z072a", "z073a",
    "z073b", "z073c", "z077c", "z078a", "z078b", "z078c",
};

// Models with the field model's joint names but not its use of them, whose
// battle file has all of the field's clips, with the same frames: z006
// (rockbomb, bomboulder). One of the two halves of the rock hangs from null14,
// which the field's clips move aside, with nothing on it there.
constexpr const char* kOwnClips[] = {"z006"};

// Texture page 31 (inn_guests.cpp keeps its guests below it), as melonDS
// lays a page out: 128 KB of texture, 32 KB of palette, at VRAM 0 here.
constexpr uint32_t kPage = 31;
constexpr uint32_t kPageTexBytes = 128 * 1024;
constexpr uint32_t kPagePalBytes = 32 * 1024;

// Title RAM (inn_guests.cpp maps it and uses it up to 0x310000).
constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kCursor = kRam + 0x310000u;     // next free byte for a .cchr
constexpr uint32_t kLastIndex = kRam + 0x310004u;  // last monster index + 1
constexpr uint32_t kTexUsed = kRam + 0x310008u;    // bytes of the page used
constexpr uint32_t kPalUsed = kRam + 0x31000Cu;
constexpr uint32_t kArea = kRam + 0x310020u;
constexpr uint32_t kPageTex = kRam + kRamSize - kPageTexBytes - kPagePalBytes;
constexpr uint32_t kPagePal = kRam + kRamSize - kPagePalBytes;
constexpr uint32_t kAreaEnd = detailed::kPartyArea;  // then the party's models
static_assert(detailed::kPartyAreaEnd <= kPageTex);

// The stack of 0x021A28A8 at the hook.
constexpr uint32_t kSpCchr = 0x1C;      // the .cchr, decompressed
constexpr uint32_t kSpCchrSize = 0x20;  // its size
constexpr uint32_t kSpFileName = 0x54;  // "<code>_f.mon"

struct File {
    std::string name;
    Bytes data;
};

// A flat NARC's files in order, with their names.
bool ReadFlatNarc(const Bytes& d, std::vector<File>* out) {
    if (d.size() < 0x10 || std::memcmp(d.data(), "NARC", 4)) return false;
    size_t pos = U16(&d[0x0C]);
    size_t fat = 0, fnt = 0, img = 0;
    for (int chunk = 0; chunk < 3; ++chunk) {
        if (pos + 8 > d.size()) return false;
        const uint32_t size = U32(&d[pos + 4]);
        if (!std::memcmp(&d[pos], "BTAF", 4)) fat = pos + 8;
        else if (!std::memcmp(&d[pos], "BTNF", 4)) fnt = pos + 8;
        else if (!std::memcmp(&d[pos], "GMIF", 4)) img = pos + 8;
        else return false;
        pos += size;
    }
    if (!fat || !fnt || !img || fat + 4 > d.size() || fnt + 8 > d.size()) return false;
    const size_t count = U16(&d[fat]);
    if (fat + 4 + count * 8 > d.size()) return false;
    size_t p = fnt + U32(&d[fnt]);
    size_t id = U16(&d[fnt + 4]);
    out->clear();
    while (p < d.size() && d[p]) {
        const uint8_t len = d[p++];
        if (len & 0x80) return false;  // a folder: not a flat archive
        if (p + len > d.size() || id >= count) return false;
        File f;
        f.name.assign(reinterpret_cast<const char*>(&d[p]), len);
        p += len;
        const size_t start = U32(&d[fat + 4 + id * 8]), end = U32(&d[fat + 8 + id * 8]);
        if (end < start || img + end > d.size()) return false;
        f.data.assign(d.begin() + img + start, d.begin() + img + end);
        out->push_back(std::move(f));
        ++id;
    }
    return out->size() == count;
}

void Put16(Bytes* b, uint32_t v) {
    b->push_back(uint8_t(v));
    b->push_back(uint8_t(v >> 8));
}
void Put32(Bytes* b, uint32_t v) {
    Put16(b, v & 0xFFFFu);
    Put16(b, v >> 16);
}

// A flat NARC of `files`, in that order.
Bytes WriteFlatNarc(const std::vector<File>& files) {
    Bytes fat, fnt, img;
    Put16(&fat, uint32_t(files.size()));
    Put16(&fat, 0);
    for (const File& f : files) {
        while (img.size() % 4) img.push_back(0xFF);
        Put32(&fat, uint32_t(img.size()));
        Put32(&fat, uint32_t(img.size() + f.data.size()));
        img.insert(img.end(), f.data.begin(), f.data.end());
    }
    while (img.size() % 4) img.push_back(0xFF);
    Put32(&fnt, 8);       // the root's names start after this entry
    Put16(&fnt, 0);       // its first file
    Put16(&fnt, 1);       // one folder
    for (const File& f : files) {
        fnt.push_back(uint8_t(f.name.size()));
        fnt.insert(fnt.end(), f.name.begin(), f.name.end());
    }
    fnt.push_back(0);
    while (fnt.size() % 4) fnt.push_back(0xFF);
    Bytes out;
    const uint32_t total = 0x10 + 8 + uint32_t(fat.size()) + 8 + uint32_t(fnt.size()) + 8 +
                           uint32_t(img.size());
    out.insert(out.end(), {'N', 'A', 'R', 'C', 0xFE, 0xFF, 0x00, 0x01});
    Put32(&out, total);
    Put16(&out, 0x10);
    Put16(&out, 3);
    auto chunk = [&](const char* tag, const Bytes& body) {
        out.insert(out.end(), tag, tag + 4);
        Put32(&out, 8 + uint32_t(body.size()));
        out.insert(out.end(), body.begin(), body.end());
    };
    chunk("BTAF", fat);
    chunk("BTNF", fnt);
    chunk("GMIF", img);
    return out;
}

// A member of a GPC2 / NARC as plain bytes.
bool MemberBytes(const l5::Archive& a, const std::string& name, Bytes* out) {
    const auto it = a.members.find(name);
    if (it == a.members.end()) return false;
    const l5::Member& m = it->second;
    if (m.block) return l5::Decompress(a.data, m.offset, out, nullptr);
    out->assign(a.data.begin() + m.offset, a.data.begin() + m.offset + m.size);
    return true;
}

// The .cchr NARC of a .mon file, decompressed.
bool CchrOf(const l5::Archive& gp2, const std::string& mon, std::vector<File>* files) {
    l5::Archive a;
    if (!MemberBytes(gp2, mon, &a.data) || !l5::ReadNarc(&a)) return false;
    for (const auto& [name, m] : a.members) {
        if (name.size() < 5 || name.compare(name.size() - 5, 5, ".cchr")) continue;
        const uint8_t* p = a.data.data() + m.offset;
        if (m.size < 4 || p[0] != 0x10) return false;
        const Bytes lz(p, p + m.size);
        Bytes plain;
        return l5::Lz10(lz, 4, U32(p) >> 8, &plain) && ReadFlatNarc(plain, files);
    }
    return false;
}

// The first model's joint names.
bool JointNames(const Bytes& d, std::vector<std::string>* out) {
    const size_t mdl = Section(d, "MDL0");
    if (!mdl || mdl + 8 + 16 > d.size()) return false;
    const size_t count = d[mdl + 8 + 1];
    const size_t data = mdl + 8 + 12 + 4 * count + 4;  // first model's datum
    if (!count || data + 4 > d.size()) return false;
    return InfoNames(d, mdl + U32(&d[data]) + 0x40, out);
}

// Whether the field model's joint and the battle model's are the same one:
// the same name, or both named after the model (b003b_f / b003b, z048a_f_00
// / z048a: the joint that holds the mesh).
bool SameJoint(const std::string& field, const std::string& battle, const std::string& code) {
    const auto named = [&](const std::string& j) { return j.compare(0, code.size(), code) == 0; };
    return field == battle || (named(field) && named(battle));
}

struct Built {
    bool ok = false;
    std::vector<File> files;  // the field .cchr's members
    size_t model = 0;         // the index of its .nsbmd
    Model battle;
};

// Built once per model code: it depends on the ROM only.
const Built& Build(const std::string& code) {
    static std::unordered_map<std::string, Built> cache;
    static l5::Archive gp2;
    static bool gp2_read = false;
    const auto it = cache.find(code);
    if (it != cache.end()) return it->second;
    Built& b = cache[code];
    for (const char* other : kOtherSize)
        if (code.compare(0, std::strlen(other), other) == 0) return b;
    if (!gp2_read) {
        gp2_read = true;
        const uint8_t* d = nullptr;
        uint32_t size = 0;
        if (nds_io_cartridge_file(kArchive, &d, &size)) {
            gp2.data.assign(d, d + size);
            if (!l5::ReadGpc2(&gp2)) gp2.members.clear();
        }
    }
    std::vector<File> battle;
    if (!CchrOf(gp2, code + "_f.mon", &b.files) || !CchrOf(gp2, code + ".mon", &battle)) return b;
    const auto model = [](const std::vector<File>& files) {
        for (size_t i = 0; i < files.size(); ++i) {
            const std::string& n = files[i].name;
            if (n.size() > 6 && !n.compare(n.size() - 6, 6, ".nsbmd")) return i;
        }
        return files.size();
    };
    b.model = model(b.files);
    const size_t bm = model(battle);
    std::vector<std::string> fj, bj;
    if (b.model == b.files.size() || bm == battle.size() ||
        !JointNames(b.files[b.model].data, &fj) || !JointNames(battle[bm].data, &bj) ||
        fj.size() > bj.size() ||
        (fj.size() < bj.size() && !nsbmd::FoldJoints(&battle[bm].data, fj.size())))
        return b;
    bool renamed = false;
    for (const char* other : kRenamedJoints) renamed |= code == other;
    for (size_t i = 0; i < fj.size() && !renamed; ++i)
        if (!SameJoint(fj[i], bj[i], code)) return b;
    for (const char* own : kOwnClips) {
        if (code.compare(0, std::strlen(own), own)) continue;
        for (File& f : b.files) {
            const std::string& n = f.name;
            if (n.size() <= 6 || n.compare(n.size() - 6, 6, ".nsbca")) continue;
            const File* clip = nullptr;
            for (const File& other : battle)
                if (other.name == n) clip = &other;
            if (!clip) return b;
            f.data = clip->data;
        }
    }
    b.ok = nsbmd::PageModel(battle[bm].data, kPage, &b.battle);
    return b;
}

void CopyToRam(uint32_t at, const Bytes& bytes) {
    for (size_t i = 0; i < bytes.size(); ++i) bus_write_u8(at + uint32_t(i), bytes[i]);
}

Bytes ReadRam(uint32_t at, uint32_t size) {
    Bytes out(size);
    for (uint32_t i = 0; i < size; ++i) out[i] = bus_read_u8(at + i);
    return out;
}

}  // namespace

bool detailed::SettingOn() { return nds_title_setting_value(kDetailedModelsId) != 0; }

// 0x021A2A24 in the field's monster loader, before the .cchr found in
// <code>_f.mon is decompressed into the monster heap; r9 = the monster's
// index in the map's list. True: [sp+0x1C] / [sp+0x20] hold the rebuilt
// .cchr in title RAM, and the loader goes on as after a decompression.
NDS_TITLE_HOOK bool Dq9DetailedMonster(uint32_t* r9, uint32_t* sp) {
    if (!detailed::SettingOn()) return false;
    if (!nds_bus_map_title_ram(kRam, kRamSize)) return false;
    // A new map's list starts again at 0: the last map's models are gone
    // with its heap.
    if (*r9 + 1 <= bus_read_u32(kLastIndex) || bus_read_u32(kCursor) < kArea) {
        bus_write_u32(kCursor, kArea);
        bus_write_u32(kTexUsed, 0);
        bus_write_u32(kPalUsed, 0);
    }
    bus_write_u32(kLastIndex, *r9 + 1);

    char name[16] = {};
    for (uint32_t i = 0; i + 1 < sizeof name; ++i) {
        name[i] = static_cast<char>(bus_read_u8(*sp + kSpFileName + i));
        if (!name[i]) break;
    }
    std::string code(name);
    if (code.size() <= 6 || code.compare(code.size() - 6, 6, "_f.mon")) return false;
    code.resize(code.size() - 6);

    const Built& b = Build(code);
    if (!b.ok) {
        std::fprintf(stderr, "[dq9-models] %s: other joints or size, field model kept\n",
                     code.c_str());
        return false;
    }
    const Model& m = b.battle;
    const uint32_t tex_at = bus_read_u32(kTexUsed), pal_at = bus_read_u32(kPalUsed);
    const uint32_t tex_end = (tex_at + uint32_t(m.tex.size()) + 15u) & ~15u;
    const uint32_t pal_end = (pal_at + uint32_t(m.pal.size()) + 15u) & ~15u;
    if (tex_end > kPageTexBytes || pal_end > kPagePalBytes) {
        std::fprintf(stderr, "[dq9-models] %s: texture page full, field model kept\n",
                     code.c_str());
        return false;
    }

    // The model, its dictionaries moved to the monster's place in the page.
    std::vector<File> files = b.files;
    Model placed = m;
    nsbmd::PlaceTextures(&placed, tex_at, pal_at);
    files[b.model].data = std::move(placed.nsbmd);
    const Bytes cchr = WriteFlatNarc(files);

    const uint32_t at = bus_read_u32(kCursor);
    const uint32_t size = uint32_t(cchr.size());
    if (at > kAreaEnd || kAreaEnd - at < size) {
        std::fprintf(stderr, "[dq9-models] %s: no title RAM left, field model kept\n",
                     code.c_str());
        return false;
    }

    // The page: what the map's earlier monsters put there, then this one's.
    CopyToRam(kPageTex + tex_at, m.tex);
    CopyToRam(kPagePal + pal_at, m.pal);
    const Bytes tex = ReadRam(kPageTex, tex_end), pal = ReadRam(kPagePal, pal_end);
    if (!nds_gpu3d_texture_page_set(kPage, 0, tex.data(), tex_end, 0, pal.data(), pal_end)) {
        std::fprintf(stderr, "[dq9-models] %s: texture page refused, field model kept\n",
                     code.c_str());
        return false;
    }
    bus_write_u32(kTexUsed, tex_end);
    bus_write_u32(kPalUsed, pal_end);

    CopyToRam(at, cchr);
    bus_write_u32(kCursor, (at + size + 31u) & ~31u);
    bus_write_u32(*sp + kSpCchr, at);
    bus_write_u32(*sp + kSpCchrSize, size);
    std::fprintf(stderr, "[dq9-models] %s: battle model (textures 0x%X+0x%zX, palettes 0x%X+0x%zX)\n",
                 code.c_str(), tex_at, m.tex.size(), pal_at, m.pal.size());
    return true;
}
