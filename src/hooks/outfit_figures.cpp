// Outfits that turn the character who wears them into a story character: with
// all of a set's items on (kOutfits), the character is drawn with that
// character's model (data/chara_sub/<code>.chr) in the field, in battle and on
// the equipment screen. See config/hooks/dq9_arm9_ov017.toml and
// dq9_arm9_ov023.toml for the guest code.
//
// A character is drawn from parts (torso, legs, face, hair, hands, feet, head
// gear, weapon, shield), each an object with a model file of its own. The
// torso is the one that carries the animations and the joints the others hang
// from. Here the figure's model takes the torso's place, refitted to the
// torso's skeleton (figure_model.h), so every animation and the weapon and
// shield work as before, and the other body parts' models lose their draw
// commands.
//
// The new model is bigger than the torso's heap, so it goes to title RAM, in
// the region inn_guests.cpp and detailed_models.cpp leave free, and the game
// uses it in place. Its textures would not fit the torso's texture VRAM either:
// they are on texture page 30 (as the monsters' in detailed_models.cpp).
//
// Only the parts that changed are loaded again when the equipment does, so
// when a character becomes a figure or stops being one the body parts are
// marked as changed. What a character is now is read from its torso's model
// file: nothing is kept outside guest memory.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "figure_model.h"
#include "gpu3d.h"
#include "io.h"
#include "l5_archive.h"
#include "nsbmd.h"
#include "title_hooks.h"

namespace {

using l5::Bytes;

struct Outfit {
    const char* name;            // for the log
    const char* model;           // data/chara_sub/<model>.chr
    std::vector<int> items;      // all of them worn; any slot but accessories
};

// To add one: its items' ids and the model's code (a humanoid one).
const std::vector<Outfit> kOutfits = {
    // Casanova clogs, Morrie's mullet, GUSTO garb, grandissimo gloves,
    // PASSION tights.
    {"Morrie", "s180", {17169, 12915, 13028, 15042, 16245}},
};
constexpr uint32_t kMaxOutfits = 4;  // models in title RAM for guests

// Title RAM (mapped with the same base and size as inn_guests.cpp).
constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kModels = kRam + 0x2B0000u;
constexpr uint32_t kModelsEnd = kRam + 0x310000u;
constexpr uint32_t kStride = 0x8000u;
// A place: outfit + 1, the owner (equipment screen), then the model file.
constexpr uint32_t kHeader = 0x20u;
constexpr uint32_t kParty = 4;    // places 0..3: the party
constexpr uint32_t kScreens = 4;  // the last 4: the equipment screen's figures
constexpr uint32_t kPlaces = kParty + kMaxOutfits + kScreens;
static_assert(kModels + kPlaces * kStride <= kModelsEnd);

constexpr uint32_t kPage = 30;

// Character parts, in the order of the loaders' tables.
enum Part { kTorso, kLegs, kFace, kHair, kHairColour, kHands, kFeet, kHead };

constexpr uint32_t kSlotTable = 0x020F33D8u;  // entry id at +8+4*id
constexpr uint32_t kLooks = 1160;             // the worn items in a character record

struct Figure {
    bool ok = false;
    nsbmd::Model model;  // on the page, its textures placed
};

// Every outfit's model, from the ROM.
const std::vector<Figure>& Figures() {
    static const std::vector<Figure> figures = [] {
        std::vector<Figure> out(kOutfits.size());
        uint32_t tex = 0, pal = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            const std::string code = kOutfits[i].model;
            const uint8_t* d = nullptr;
            uint32_t size = 0;
            l5::Archive a;
            if (nds_io_cartridge_file(("data/chara_sub/" + code + ".chr").c_str(), &d, &size))
                a.data.assign(d, d + size);
            if (l5::ReadNarc(&a)) {
                const auto it = a.members.find(code + ".nsbmd");
                if (it != a.members.end()) {
                    const auto from = a.data.begin() + it->second.offset;
                    out[i].ok = nsbmd::PageModel(Bytes(from, from + it->second.size), kPage,
                                                 &out[i].model);
                }
            }
            if (!out[i].ok) {
                std::fprintf(stderr, "[dq9-outfit] %s: model %s not read\n", kOutfits[i].name,
                             code.c_str());
                continue;
            }
            nsbmd::PlaceTextures(&out[i].model, tex, pal);
            tex = (tex + uint32_t(out[i].model.tex.size()) + 15u) & ~15u;
            pal = (pal + uint32_t(out[i].model.pal.size()) + 15u) & ~15u;
        }
        return out;
    }();
    return figures;
}

// The page: every figure's textures, always the same.
bool SetPage() {
    Bytes tex, pal;
    for (const Figure& f : Figures()) {
        if (!f.ok) continue;
        tex.resize((tex.size() + 15) & ~size_t{15});
        pal.resize((pal.size() + 15) & ~size_t{15});
        tex.insert(tex.end(), f.model.tex.begin(), f.model.tex.end());
        pal.insert(pal.end(), f.model.pal.begin(), f.model.pal.end());
    }
    return nds_gpu3d_texture_page_set(kPage, 0, tex.data(), uint32_t(tex.size()), 0,
                                      pal.data(), uint32_t(pal.size()));
}

// The outfit a character record wears, or -1. Its items (s16): torso, legs,
// face, hair, arms, feet, head, weapon, shield, accessory.
int WornOutfit(uint32_t record) {
    if (!record) return -1;
    for (size_t i = 0; i < kOutfits.size() && i < kMaxOutfits; ++i) {
        bool all = true;
        for (int item : kOutfits[i].items) {
            bool worn = false;
            for (uint32_t s = 0; s < 9 && !worn; ++s)
                worn = bus_read_u16(record + kLooks + 2 * s) == item;
            all &= worn;
        }
        if (all && Figures()[i].ok) return int(i);
    }
    return -1;
}

bool InModels(uint32_t addr) { return addr >= kModels && addr < kModelsEnd; }

// The outfit an object (a torso) is drawn as now, or -1.
int DrawnOutfit(uint32_t object) {
    const uint32_t model = bus_read_u32(object + 8);
    const uint32_t file = model ? bus_read_u32(model + 92) : 0;
    if (!InModels(file) || !nds_bus_title_ram_contains(file)) return -1;
    return int(bus_read_u32(file - kHeader)) - 1;
}

uint32_t SlotObject(int id) {
    return id >= 0 && id < 233 ? bus_read_u32(kSlotTable + 8 + 4 * uint32_t(id)) : 0;
}

uint32_t CharacterRecord(int id) {
    const uint32_t chr = SlotObject(id);
    return chr ? bus_read_u32(chr + 336) : 0;
}

Bytes ReadFile(uint32_t at, uint32_t size) {
    Bytes out(size);
    for (uint32_t i = 0; i < size; ++i) out[i] = bus_read_u8(at + i);
    return out;
}

uint32_t PlaceAt(uint32_t place) { return kModels + place * kStride; }

// The equipment screen's place for a figure object: the one it had, else
// each in turn.
uint32_t ScreenPlace(uint32_t object) {
    constexpr uint32_t kFirst = kParty + kMaxOutfits;
    for (uint32_t i = 0; i < kScreens; ++i)
        if (bus_read_u32(PlaceAt(kFirst + i) + 4) == object) return kFirst + i;
    const uint32_t turn = bus_read_u32(PlaceAt(kFirst) + 8) % kScreens;
    bus_write_u32(PlaceAt(kFirst) + 8, turn + 1);
    return kFirst + turn;
}

// The torso's file (*data, *size) := the outfit's model on its skeleton.
void SwapTorso(int outfit, uint32_t place, uint32_t owner, uint32_t* data, uint32_t* size) {
    const char* name = kOutfits[outfit].name;
    Bytes made;
    if (*size > 0x10000u ||
        !figure::Refit(Figures()[outfit].model.nsbmd, ReadFile(*data, *size), &made) ||
        made.size() > kStride - kHeader || !SetPage()) {
        std::fprintf(stderr, "[dq9-outfit] %s: could not be fitted\n", name);
        return;
    }
    const uint32_t at = PlaceAt(place);
    bus_write_u32(at, uint32_t(outfit) + 1);
    bus_write_u32(at + 4, owner);
    for (size_t i = 0; i < made.size(); ++i)
        bus_write_u8(at + kHeader + uint32_t(i), made[i]);
    *data = at + kHeader;
    *size = uint32_t(made.size());
    std::fprintf(stderr, "[dq9-outfit] %s: model at 0x%08X, 0x%X bytes\n", name, *data, *size);
}

// A body part's file, in the buffer it was loaded to: draws nothing.
void HidePart(uint32_t data, uint32_t size) {
    if (size > 0x10000u) return;
    for (size_t at : figure::DrawCommands(ReadFile(data, size)))
        bus_write_u16(data + uint32_t(at), 0);
}

// Whether a character's body parts are a figure's. While its torso is still
// loading (its request is not -1) that is what is worn, else what the torso
// became.
bool IsFigure(bool loading, uint32_t torso, uint32_t record) {
    return loading ? WornOutfit(record) >= 0 : torso && DrawnOutfit(torso) >= 0;
}

bool Hidden(uint32_t part) {
    return part == kLegs || part == kFace || part == kHair || part == kHands || part == kFeet ||
           part == kHead;
}

}  // namespace

// 0x021B38C8 entry (r0 = the task that loads a character's changed parts;
// s16 +8 the character's slot): a part is loaded when the item id kept in its
// object (+2) is not the worn one, so becoming a figure, or no longer being
// one, makes the body parts' ids stale.
NDS_TITLE_HOOK void Dq9OutfitReload(uint32_t* r0) {
    const int id = static_cast<int16_t>(bus_read_u16(*r0 + 8));
    const uint32_t torso = SlotObject(id);
    if (!torso) return;
    const int worn = WornOutfit(CharacterRecord(id));
    if (worn >= 0 && !nds_bus_map_title_ram(kRam, kRamSize)) return;
    if (worn == DrawnOutfit(torso)) return;
    // Torso, legs, face, hair, hair colour, hands, feet, head gear.
    for (int part : {id, 12 * id + 19, 12 * id + 20, 12 * id + 21, 12 * id + 22, 12 * id + 23,
                     12 * id + 25, 12 * id + 27}) {
        const uint32_t object = SlotObject(part);
        if (object) bus_write_u16(object + 2, 0xFFFFu);
    }
}

// 0x021B3F6C, a part's file is loaded (r9 = the part, r10 = the task) and
// its model is about to be set up from it (r2 = the file, r3 = its size).
NDS_TITLE_HOOK void Dq9OutfitPart(uint32_t* r9, uint32_t* r10, uint32_t* r2, uint32_t* r3) {
    if (*r9 != kTorso && !Hidden(*r9)) return;
    const int id = static_cast<int16_t>(bus_read_u16(*r10 + 8));
    if (*r9 == kTorso) {
        const int worn = WornOutfit(CharacterRecord(id));
        if (worn < 0 || !nds_bus_map_title_ram(kRam, kRamSize)) return;
        // Inn guests share slot 5, and a place per outfit.
        const uint32_t place = uint32_t(id) < kParty ? uint32_t(id) : kParty + uint32_t(worn);
        SwapTorso(worn, place, 0, r2, r3);
    } else if (IsFigure(static_cast<int32_t>(bus_read_u32(*r10 + 16)) >= 0, SlotObject(id),
                        CharacterRecord(id))) {
        HidePart(*r2, *r3);
    }
}

// 0x021E5104, the same on the equipment screen (r8 = the part, r10 = the
// figure: its parts' objects, 172 bytes each; the character record at +0xC18).
NDS_TITLE_HOOK void Dq9OutfitScreenPart(uint32_t* r8, uint32_t* r10, uint32_t* r2,
                                        uint32_t* r3) {
    if (*r8 == kTorso) {
        const int worn = WornOutfit(bus_read_u32(*r10 + 0xC18));
        if (worn < 0 || !nds_bus_map_title_ram(kRam, kRamSize)) return;
        SwapTorso(worn, ScreenPlace(*r10), *r10, r2, r3);
    } else if (Hidden(*r8) &&
               IsFigure(static_cast<int16_t>(bus_read_u16(*r10 + 3060)) >= 0, *r10,
                        bus_read_u32(*r10 + 0xC18))) {
        HidePart(*r2, *r3);
    }
}

// 0x0207E3F0 entry, copies a model file (r2, r3 = its size) to the heap r1
// for the model r0. A figure's is used where it is. True returns.
NDS_TITLE_HOOK bool Dq9OutfitInPlace(uint32_t* r0, uint32_t* r2, uint32_t* r3) {
    if (!InModels(*r2) || !nds_bus_title_ram_contains(*r2)) return false;
    bus_write_u32(*r0 + 92, *r2);
    bus_write_u32(*r0 + 96, *r3);
    return true;
}

// 0x021E5554, the equipment screen writes the skin colours into a part's
// palette VRAM (r0 = the part's TEX0, 0 to skip it). A figure has none there.
NDS_TITLE_HOOK void Dq9OutfitScreenColours(uint32_t* r0) {
    if (InModels(*r0) && nds_bus_title_ram_contains(*r0)) *r0 = 0;
}
