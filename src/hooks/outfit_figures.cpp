// Outfits that turn the character who wears them into a story character: with
// Quality of life > Special Costumes on ([title] special_costumes, off by
// default) and all of a set's items on (kOutfits), the character is drawn with that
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
//
// A bow being shot and a whip being cracked are objects of their own, whose
// clips put them in the hand of a normal body. A figure's hand is elsewhere
// (Trode's by 4 units), so they are drawn moved by the difference.
//
// The same hooks give the party detailed models (detailed_characters.h). An
// outfit's figure comes first.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "detailed_characters.h"
#include "figure_model.h"
#include "gpu3d.h"
#include "io.h"
#include "l5_archive.h"
#include "nsbca.h"
#include "nsbmd.h"
#include "outfit_figures.h"
#include "title_hooks.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kSpecialCostumes = {
    "special_costumes",
    "Special Costumes",
    "Wearing a special guest's entire equipment set changes you into that guest.",
    0, 1, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    0,
};

const int kSpecialCostumesId = nds_title_setting_register(&kSpecialCostumes);

using l5::Bytes;

struct Outfit {
    const char* name;            // for the log
    const char* model;           // data/chara_sub/<model>.chr
    std::vector<int> items;      // all of them worn; any slot but accessories
};

// The special guests' sets: what each of them gives, as in the game's own
// costume accolades. To add one: its items' ids and the model's code (a
// humanoid one).
const std::vector<Outfit> kOutfits = {
    {"Prince of Cannock", "s159", {13491, 16235, 12901, 15094, 17194}},
    {"Princess of Moonbrooke", "s160", {13513, 12780, 17172}},
    {"Alena", "s161", {13696, 16390, 12494, 15097, 17191}},
    {"Kiryl", "s162", {13316, 16236, 12426, 17173}},
    {"Borya", "s163", {13317, 12902, 17158}},
    {"Meena", "s164", {13514, 12904, 15031, 17421}},
    {"Maya", "s165", {13615, 16310, 12903, 15030, 17420}},
    {"Torneko", "s166", {13318, 16237, 12430, 17419}},
    {"Ragnar", "s167", {13193, 12192, 15096, 17392}},
    {"Bianca", "s168", {13616, 12907, 15034, 17176}},
    {"Nera", "s169", {13515, 12908, 15035, 17177}},
    {"Debora", "s170", {13621, 12806, 17410}},
    {"Milly", "s171", {13516, 16241, 12910, 15037, 17179}},
    {"Carver", "s172", {13025, 16240, 12909, 15036, 17178}},
    {"Ashlynn", "s173", {13617, 12911, 15038, 17160}},
    {"Kiefer", "s174", {13026, 16243, 12912, 15091, 17163}},
    {"Maribel", "s175", {13517, 12781, 17164}},
    {"Jessica", "s176", {13518, 12913, 17167}},
    {"Angelo", "s177", {13211, 16252, 12914, 15041, 17168}},
    {"Yangus", "s178", {13027, 16244, 12431, 15040, 17166}},
    {"King Trode", "s179", {13320, 12501, 17165}},
    {"Morrie", "s180", {13028, 16245, 12915, 15042, 17169}},
    {"Fleurette", "s181", {13619, 16248, 12804, 17152}},
};

// Title RAM (mapped with the same base and size as inn_guests.cpp).
constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kModels = kRam + 0x2B0000u;
constexpr uint32_t kModelsEnd = kRam + 0x310000u;
constexpr uint32_t kStride = 0x5000u;  // the biggest model takes 0x47B8
// A place: outfit + 1, whose it is (equipment screen: the figure object; inn
// guests: the model's hash), the group's counter (in its first place), when it
// was last taken (inn guests), then the model file.
constexpr uint32_t kHeader = 0x20u;
constexpr uint32_t kParty = 4;    // places 0..3: the party
constexpr uint32_t kScreens = 4;  // then the equipment screen's figures
constexpr uint32_t kGuests = 11;  // then the inn guests: a room seats 6
constexpr uint32_t kPlaces = kParty + kScreens + kGuests;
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
                                                 &out[i].model) &&
                                nsbmd::CutTextures(&out[i].model);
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
    if (!record || !nds_title_setting_value(kSpecialCostumesId)) return -1;
    for (size_t i = 0; i < kOutfits.size(); ++i) {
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

// The place for the torso of a party member in a slot: the slot's, or another
// when a figure that came from that slot still has it (joining or leaving
// another player's world moves characters to other slots with their models,
// 0x021C32B0).
uint32_t PartyPlace(int id) {
    uint32_t taken = 0;
    for (int other = 0; other < int(kParty); ++other) {
        const uint32_t torso = other == id ? 0 : SlotObject(other);
        if (!torso || DrawnOutfit(torso) < 0) continue;
        const uint32_t place = (bus_read_u32(bus_read_u32(torso + 8) + 92) - kModels) / kStride;
        if (place < kParty) taken |= 1u << place;
    }
    uint32_t place = uint32_t(id);
    for (uint32_t i = 0; i < kParty && (taken >> place & 1u); ++i) place = i;
    return place;
}

// The equipment screen's place for a figure object: the one it had, else
// each in turn.
uint32_t ScreenPlace(uint32_t object) {
    constexpr uint32_t kFirst = kParty;
    for (uint32_t i = 0; i < kScreens; ++i)
        if (bus_read_u32(PlaceAt(kFirst + i) + 4) == object) return kFirst + i;
    const uint32_t turn = bus_read_u32(PlaceAt(kFirst) + 8) % kScreens;
    bus_write_u32(PlaceAt(kFirst) + 8, turn + 1);
    return kFirst + turn;
}

// An inn guest's place for a model: the one that has the same already, else the
// one taken longest ago, never one of the guests in the room.
uint32_t GuestPlace(int outfit, uint32_t hash) {
    constexpr uint32_t kFirst = kParty + kScreens;
    uint32_t place = kFirst;
    for (uint32_t i = 0; i < kGuests; ++i) {
        const uint32_t at = PlaceAt(kFirst + i);
        if (bus_read_u32(at) == uint32_t(outfit) + 1 && bus_read_u32(at + 4) == hash) {
            place = kFirst + i;
            break;
        }
        if (bus_read_u32(at + 12) < bus_read_u32(PlaceAt(place) + 12)) place = kFirst + i;
    }
    const uint32_t now = bus_read_u32(PlaceAt(kFirst) + 8) + 1;
    bus_write_u32(PlaceAt(kFirst) + 8, now);
    bus_write_u32(PlaceAt(place) + 12, now);
    return place;
}

// FNV-1a.
uint32_t Hash(const Bytes& d) {
    uint32_t h = 0x811C9DC5u;
    for (uint8_t b : d) h = (h ^ b) * 0x01000193u;
    return h;
}

// The outfit's model on the skeleton of the torso's file.
bool FitTorso(int outfit, uint32_t data, uint32_t size, Bytes* made) {
    if (size <= 0x10000u &&
        figure::Refit(Figures()[outfit].model.nsbmd, ReadFile(data, size), made) &&
        made->size() <= kStride - kHeader && SetPage())
        return true;
    std::fprintf(stderr, "[dq9-outfit] %s: could not be fitted\n", kOutfits[outfit].name);
    return false;
}

// The torso's file (*data, *size) := that model, in its place.
void SwapTorso(int outfit, const Bytes& made, uint32_t place, uint32_t owner, uint32_t* data,
               uint32_t* size) {
    const uint32_t at = PlaceAt(place);
    bus_write_u32(at, uint32_t(outfit) + 1);
    bus_write_u32(at + 4, owner);
    for (size_t i = 0; i < made.size(); ++i)
        bus_write_u8(at + kHeader + uint32_t(i), made[i]);
    *data = at + kHeader;
    *size = uint32_t(made.size());
    std::fprintf(stderr, "[dq9-outfit] %s: model at 0x%08X, 0x%X bytes\n", kOutfits[outfit].name,
                 *data, *size);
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

struct GuestMemory {
    uint32_t U16(uint32_t at) const { return bus_read_u16(at); }
    uint32_t U32(uint32_t at) const { return bus_read_u32(at); }
};

// The pose an object is drawn in: each joint's own matrix, from the
// animations playing on it (one, or two while one fades into the other).
// Their list is at +16 of its model: frame, share, the animation, next at
// +16, the model's joints it moves from +26 (bit 8 set, bits 0-7 its own).
bool ReadPose(uint32_t object, size_t joints, std::vector<figure::Matrix>* pose) {
    pose->assign(joints, figure::Matrix{});
    for (figure::Matrix& j : *pose)
        for (double& v : j.turn) v = 0.0;
    double whole = 0.0;
    uint32_t playing = bus_read_u32(bus_read_u32(object + 8) + 16);
    for (int n = 0; playing && n < 4; ++n, playing = bus_read_u32(playing + 16)) {
        const double share = int32_t(bus_read_u32(playing + 4)) / 4096.0;
        const uint32_t anim = bus_read_u32(playing + 8);
        if (share <= 0.0) continue;
        if (!anim || bus_read_u8(playing + 25) < joints) return false;
        for (size_t j = 0; j < joints; ++j) {
            const uint32_t map = bus_read_u16(playing + 26 + 2 * uint32_t(j));
            figure::Matrix m;
            if ((map & 0x300u) != 0x100u ||
                !nsbca::Joint(GuestMemory{}, anim, map & 0xFFu,
                              int32_t(bus_read_u32(playing)) / 4096.0, &m))
                return false;
            for (int k = 0; k < 9; ++k) (*pose)[j].turn[k] += m.turn[k] * share;
            for (int k = 0; k < 3; ++k) (*pose)[j].move[k] += m.move[k] * share;
        }
        whole += share;
    }
    if (whole <= 0.0) return false;
    for (figure::Matrix& j : *pose) {
        for (double& v : j.move) v /= whole;
        nsbca::Square(j.turn);
    }
    return true;
}

// The model file of an object, or none.
Bytes ObjectModel(uint32_t object) {
    const uint32_t model = object ? bus_read_u32(object + 8) : 0;
    const uint32_t file = model ? bus_read_u32(model + 92) : 0;
    const uint32_t size = file ? bus_read_u32(model + 96) : 0;
    return size && size <= 0x10000u ? ReadFile(file, size) : Bytes{};
}

// Whether a character without an outfit gets the detailed models. Only the
// party: inn guests (slot 5) keep the field's.
bool GetsDetailed(int id) {
    return uint32_t(id) < kParty && detailed::SettingOn() && WornOutfit(CharacterRecord(id)) < 0;
}

}  // namespace

namespace {

// A part is loaded when the item id kept in its object (+2) is not the worn
// one, so becoming a figure, or no longer being one, makes the body parts' ids
// stale. The same goes for the detailed models, and for all the parts. False:
// the character is drawn as it should be.
bool MarkStale(int id) {
    const uint32_t torso = SlotObject(id);
    if (!torso) return false;
    const int worn = WornOutfit(CharacterRecord(id));
    if (worn >= 0 && !nds_bus_map_title_ram(kRam, kRamSize)) return false;
    const bool detail = GetsDetailed(id);
    if (detail != detailed::IsDetailed(torso)) {
        for (int part : {12 * id + 28, 12 * id + 29}) {  // weapon, shield
            const uint32_t object = SlotObject(part);
            if (object) bus_write_u16(object + 2, 0xFFFFu);
        }
    } else if (worn == DrawnOutfit(torso)) {
        return false;
    }
    // Torso, legs, face, hair, hair colour, hands, feet, head gear.
    for (int part : {id, 12 * id + 19, 12 * id + 20, 12 * id + 21, 12 * id + 22, 12 * id + 23,
                     12 * id + 25, 12 * id + 27}) {
        const uint32_t object = SlotObject(part);
        if (object) bus_write_u16(object + 2, 0xFFFFu);
    }
    return true;
}

// The task that loads a party member's changed parts, queued as the game does
// after an equipment change (0x0218F5A4): one of the field's 12 nodes of 72
// bytes, set up as by 0x021B2F64 and appended to the queue +14080 points at (0x020469C4).
void QueueLoad(uint32_t field, int id) {
    constexpr uint32_t kQueue = 14080u, kNodes = 14140u, kNodeBytes = 72u;
    uint32_t node = 0;
    for (uint32_t i = 0; i < 12; ++i) {
        const uint32_t at = field + kNodes + i * kNodeBytes;
        if (!bus_read_u8(at + 2)) {
            if (!node) node = at;
        } else if (!bus_read_u8(at + 3) && static_cast<int16_t>(bus_read_u16(at + 8)) == id) {
            return;  // already queued
        }
    }
    if (!node) return;
    for (uint32_t o = 0; o < kNodeBytes; o += 4) bus_write_u32(node + o, o < 16 ? 0u : ~0u);
    bus_write_u8(node, 19);  // the task's kind
    bus_write_u16(node + 8, uint16_t(id));
    if (bus_read_u32(SlotObject(id) + 396) & 0x40u) bus_write_u8(node + 11, 4);
    const uint32_t queue = bus_read_u32(field + kQueue);
    const uint32_t tail = bus_read_u32(queue) ? bus_read_u32(queue + 4) : 0;
    bus_write_u32(tail ? tail + 4 : queue, node);
    bus_write_u32(queue + 4, node);
    bus_write_u8(node + 2, 1);
}

}  // namespace

// Once a field step (mouse_menus.cpp's Dq9TopScreenClick). The game reloads a
// character only after an equipment change, so a change of Special Costumes or
// Detailed models is applied from here.
void outfit::ApplySettings(uint32_t field) {
    static int applied = -1;
    const int now = nds_title_setting_value(kSpecialCostumesId) * 2 + detailed::SettingOn();
    if (now == applied) return;
    applied = now;
    for (int id = 0; id < int(kParty); ++id)
        if (MarkStale(id)) QueueLoad(field, id);
}

void outfit::LooksChanged(uint32_t character) {
    for (int id = 0; id < int(kParty); ++id) {
        if (!character || CharacterRecord(id) != character) continue;
        // As MarkStale, and the weapon and shield, which undo the body's size.
        for (int part : {id, 12 * id + 19, 12 * id + 20, 12 * id + 21, 12 * id + 22, 12 * id + 23,
                         12 * id + 25, 12 * id + 27, 12 * id + 28, 12 * id + 29}) {
            const uint32_t object = SlotObject(part);
            if (object) bus_write_u16(object + 2, 0xFFFFu);
        }
    }
}

// 0x021B38C8 entry (r0 = the task that loads a character's changed parts;
// s16 +8 the character's slot).
NDS_TITLE_HOOK void Dq9OutfitReload(uint32_t* r0) {
    const int id = static_cast<int16_t>(bus_read_u16(*r0 + 8));
    if (!MarkStale(id) && GetsDetailed(id)) detailed::MarkHandsAndFeet(id);
}

// 0x021B3F6C, a part's file is loaded (r9 = the part, r10 = the task) and
// its model is about to be set up from it (r2 = the file, r3 = its size).
NDS_TITLE_HOOK void Dq9OutfitPart(uint32_t* r9, uint32_t* r10, uint32_t* r2, uint32_t* r3) {
    const int id = static_cast<int16_t>(bus_read_u16(*r10 + 8));
    if (GetsDetailed(id)) {
        detailed::SwapPart(id, *r9, r2, r3);
        return;
    }
    if (*r9 != kTorso && !Hidden(*r9)) return;
    if (*r9 == kTorso) {
        const int worn = WornOutfit(CharacterRecord(id));
        if (worn < 0 || !nds_bus_map_title_ram(kRam, kRamSize)) return;
        Bytes made;
        if (!FitTorso(worn, *r2, *r3, &made)) return;
        // Inn guests share slot 5.
        const uint32_t hash = Hash(made);
        SwapTorso(worn, made, uint32_t(id) < kParty ? PartyPlace(id) : GuestPlace(worn, hash), hash,
                  r2, r3);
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
        Bytes made;
        if (FitTorso(worn, *r2, *r3, &made))
            SwapTorso(worn, made, ScreenPlace(*r10), *r10, r2, r3);
    } else if (Hidden(*r8) &&
               IsFigure(static_cast<int16_t>(bus_read_u16(*r10 + 3060)) >= 0, *r10,
                        bus_read_u32(*r10 + 0xC18))) {
        HidePart(*r2, *r3);
    }
}

// 0x0207E3F0 entry, copies a model file (r2, r3 = its size) to the heap r1
// for the model r0. A figure's or a detailed one is used where it is. True
// returns.
NDS_TITLE_HOOK bool Dq9OutfitInPlace(uint32_t* r0, uint32_t* r2, uint32_t* r3) {
    if (!(InModels(*r2) || detailed::InArea(*r2)) || !nds_bus_title_ram_contains(*r2)) return false;
    bus_write_u32(*r0 + 92, *r2);
    bus_write_u32(*r0 + 96, *r3);
    return true;
}

// 0x021E5554, the equipment screen writes the skin colours into a part's
// palette VRAM (r0 = the part's TEX0, 0 to skip it). A figure has none there.
NDS_TITLE_HOOK void Dq9OutfitScreenColours(uint32_t* r0) {
    if (InModels(*r0) && nds_bus_title_ram_contains(*r0)) *r0 = 0;
}

// 0x02035B30, an object's place, turn and scale are set and about to be used
// (r5 = the object). The bow or whip of an attack is object 200, with the
// character's slot at +2 (0x021E63B0).
NDS_TITLE_HOOK void Dq9OutfitWeapon(uint32_t* r5) {
    constexpr int kAttackWeapon = 200;
    constexpr uint32_t kTurn = 0x0210A0CCu, kPlace = 0x0210A0F0u, kScale = 0x0210A0FCu;
    if (SlotObject(kAttackWeapon) != *r5) return;
    const int id = static_cast<int16_t>(bus_read_u16(*r5 + 2));
    if (id < 0 || id >= int(kParty)) return;
    const uint32_t torso = SlotObject(id);
    if (!torso) return;
    const bool detail = detailed::IsDetailed(torso);
    if (!detail && DrawnOutfit(torso) < 0) return;
    const double rise = detail ? detailed::kReach : 1.0;  // the weapon grows with the body
    figure::Skeleton weapon, body;
    if (!figure::ReadSkeleton(ObjectModel(*r5), &weapon)) return;
    const char* hand = weapon.Find("yumi") >= 0 ? "arm1L" : weapon.Find("root_1") >= 0 ? "arm1R" : nullptr;
    if (!hand) return;
    const Bytes model = ObjectModel(torso);
    std::vector<figure::Matrix> pose;
    double off[3];
    if (!figure::ReadSkeleton(model, &body) || !ReadPose(torso, body.joints.size(), &pose) ||
        !figure::JointOffset(model, pose, hand, off, rise))
        return;
    const auto fx = [](uint32_t at) { return int32_t(bus_read_u32(at)) / 4096.0; };
    for (uint32_t k = 0; k < 3; ++k) off[k] *= fx(kScale + 4 * k);
    for (uint32_t c = 0; c < 3; ++c) {
        double v = fx(kPlace + 4 * c);
        for (uint32_t k = 0; k < 3; ++k) v += off[k] * fx(kTurn + 4 * (3 * k + c));
        bus_write_u32(kPlace + 4 * c, uint32_t(int32_t(std::lround(v * 4096.0))));
    }
    if (detail)
        for (uint32_t k = 0; k < 3; ++k)
            bus_write_u32(kScale + 4 * k,
                          uint32_t(int32_t(std::lround(fx(kScale + 4 * k) * rise * 4096.0))));
}
