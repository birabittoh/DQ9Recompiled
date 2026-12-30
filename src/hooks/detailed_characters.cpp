// Detailed models, the characters (the setting is in detailed_models.cpp): the
// party is drawn with the equipment screen's models in the field and in battle.
// detailed_parts.h makes the models; the hooks that load a character's parts
// are outfit_figures.cpp's, which has the word on a party member who is one of
// its figures. See config/hooks/dq9_arm9.toml and dq9_arm9_ov017.toml.
//
// The models are bigger than the parts' heaps and go to title RAM, a fixed
// place for each part of each of the four, where the game uses them as they
// are. Which of the four is a character's is read from the models it has now,
// not its slot: joining another player's world or leaving it moves characters
// to other slots with the models they have (0x021C32B0).
// Their textures are on texture page 29, laid out the same way and kept in
// title RAM too: the page is always set whole.
//
// Weapons keep their field model in battle, a fifth bigger as the hands are.
// Battles do not load the parts again, so the weapon's model is changed when it
// is drawn, and so is its place on the joint it hangs from (Dq9DetailedWeapon):
// the game writes that when a weapon is drawn or put away.
//
// Nothing is kept outside guest memory but what comes from the ROM.
#include "detailed_characters.h"

#include <cstdio>

#include "detailed_parts.h"
#include "dq9_scene.h"
#include "gpu3d.h"
#include "hide_helmets.h"
#include "io.h"
#include "title_hooks.h"

namespace detailed {

const double kReach = kRise * kWhole;

namespace {

constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kPage = 29;
constexpr uint32_t kParty = 4;

// The parts with a model, their room in title RAM (the header and the biggest
// model) and in the page.
struct Room {
    int part;
    uint32_t file, tex, pal;
};
constexpr Room kRooms[] = {
    {kTorso, 0x5400, 0x1800, 0x240}, {kLegs, 0x3000, 0x800, 0x80},  {kFace, 0x900, 0x800, 0x40},
    {kHair, 0x1C00, 0x800, 0x40},    {kHead, 0x1B00, 0x800, 0x40},  {kWeapon, 0x1400, 0x800, 0x40},
    {kShield, 0xC00, 0x800, 0x40},
};
constexpr Room Total() {
    Room t{0, 0, 0, 0};
    for (const Room& r : kRooms) {
        t.file += r.file;
        t.tex += r.tex;
        t.pal += r.pal;
    }
    return t;
}
constexpr uint32_t kFiles = Total().file, kTex = Total().tex, kPal = Total().pal;
constexpr uint32_t kPageTex = kPartyArea + kParty * kFiles;
constexpr uint32_t kPagePal = kPageTex + kParty * kTex;
static_assert(kPagePal + kParty * kPal <= kPartyAreaEnd);
static_assert(kParty * kTex <= 128 * 1024 && kParty * kPal <= 32 * 1024);

// A place: a header, then the model file. The header is the weapon's:
// which model is there, and its place and size as the game set them and as they
// were changed to.
constexpr uint32_t kHeader = 0x40;
constexpr uint32_t kShown = 0x00;      // Shown
constexpr uint32_t kGameAt = 0x04;     // three words
constexpr uint32_t kOurAt = 0x10;
constexpr uint32_t kGameSize = 0x1C;   // s16 x 3 in the object, all the same
constexpr uint32_t kOurSize = 0x20;
enum Shown : uint32_t { kNone, kDetailed, kField };

// In a file as Write makes it: its model, and in that the counts of joints and
// materials; and where its header says the TEX0 is.
constexpr uint32_t kModel = 0x48, kJoints = kModel + 0x17, kMaterials = kModel + 0x18;
constexpr uint32_t kTexSection = 0x14;

constexpr uint32_t kSlotTable = 0x020F33D8u;  // object by id at +8+4*id
constexpr uint32_t kLooks = 1160;             // the worn items in a character record

// Objects of a character `id`: itself is the torso, the others at 12 * id + these.
constexpr int kHandsObject = 23, kFeetObject = 25, kWeaponObject = 28;

// The joints a weapon in the hand hangs from, in the field's bodies.
constexpr int kLeftArm = 5, kRightArm = 7;

struct Place {
    uint32_t file, tex, pal;  // the file's in title RAM, the others' in the page
    Room room;
};

uint32_t SlotObject(int id) { return bus_read_u32(kSlotTable + 8 + 4 * uint32_t(id)); }

// Which of the four places the character in a slot has models in, or -1.
int PlaceInUse(int id) {
    for (int object : {id, 12 * id + 19, 12 * id + 20, 12 * id + 21, 12 * id + 27, 12 * id + 28,
                       12 * id + 29}) {
        const uint32_t at = SlotObject(object);
        if (!IsDetailed(at)) continue;
        const uint32_t place = (bus_read_u32(bus_read_u32(at + 8) + 92) - kPartyArea) / kFiles;
        if (place < kParty) return int(place);
    }
    return -1;
}

// The place of the character in a slot: the one it has, else its slot's, or
// another when someone who came from that slot still has it.
uint32_t PlaceIndex(int id) {
    const int own = PlaceInUse(id);
    if (own >= 0) return uint32_t(own);
    uint32_t taken = 0;
    for (int other = 0; other < int(kParty); ++other) {
        const int place = other == id ? -1 : PlaceInUse(other);
        if (place >= 0) taken |= 1u << place;
    }
    uint32_t place = uint32_t(id);
    for (uint32_t i = 0; i < kParty && (taken >> place & 1u); ++i) place = i;
    return place;
}

bool PlaceOf(int id, int part, Place* out) {
    const uint32_t place = PlaceIndex(id);
    *out = {kPartyArea + place * kFiles, place * kTex, place * kPal, {}};
    for (const Room& r : kRooms) {
        out->room = r;
        if (r.part == part) return true;
        out->file += r.file;
        out->tex += r.tex;
        out->pal += r.pal;
    }
    return false;
}

const Files& Rom() {
    static const Files files(nds_io_cartridge_file);
    return files;
}

int S16(uint32_t at) { return static_cast<int16_t>(bus_read_u16(at)); }

uint32_t Record(int id) {
    const uint32_t chr = SlotObject(id);
    return chr ? bus_read_u32(chr + 336) : 0;
}

Look ReadLook(uint32_t record) {
    Look look;
    for (size_t i = 0; i < look.items.size(); ++i)
        look.items[i] = S16(record + kLooks + 2 * uint32_t(i));
    if (helmets::Hidden()) look.items[6] = -1;  // its hair is the whole one
    const uint32_t bits = bus_read_u8(record + kLooks + 0x14);
    look.female = int(bits & 1u);
    look.skin = int(bits >> 1 & 7u);
    look.eyes = int(bits >> 4 & 7u);
    look.hair_colour = int(bus_read_u8(record + kLooks + 0x15) & 15u);
    look.underwear = int(bus_read_u8(record + 0x56A));
    look.weapon_kind = int(bus_read_u32(record + 668) >> 4 & 31u);
    return look;
}

Bytes ReadRam(uint32_t at, uint32_t size) {
    Bytes out((size + 3u) & ~3u);
    for (uint32_t i = 0; i < size; i += 4) Set32(&out, i, bus_read_u32(at + i));
    out.resize(size);
    return out;
}

void WriteRam(uint32_t at, Bytes bytes) {
    Align(&bytes);
    for (uint32_t i = 0; i < bytes.size(); i += 4) bus_write_u32(at + i, U32(&bytes[i]));
}

// A model in its place, its textures in the page. False if it does not fit.
bool Store(const Place& place, Model* m, uint32_t* size) {
    if (m->tex.size() > place.room.tex || m->pal.size() > place.room.pal) return false;
    MoveTextures(m, place.tex, place.pal);
    const Bytes file = Write(*m);
    if (file.size() + kHeader > place.room.file) return false;
    WriteRam(place.file + kHeader, file);
    WriteRam(kPageTex + place.tex, m->tex);
    WriteRam(kPagePal + place.pal, m->pal);
    const Bytes tex = ReadRam(kPageTex, kParty * kTex), pal = ReadRam(kPagePal, kParty * kPal);
    *size = uint32_t(file.size());
    return nds_gpu3d_texture_page_set(kPage, 0, tex.data(), uint32_t(tex.size()), 0, pal.data(),
                                      uint32_t(pal.size()));
}

}  // namespace

bool InArea(uint32_t addr) { return addr >= kPartyArea && addr < kPartyAreaEnd; }

bool IsDetailed(uint32_t object) {
    const uint32_t model = object ? bus_read_u32(object + 8) : 0;
    const uint32_t file = model ? bus_read_u32(model + 92) : 0;
    return InArea(file) && nds_bus_title_ram_contains(file);
}

void MarkHandsAndFeet(int id) {
    const uint32_t record = Record(id);
    if (!record) return;
    const auto changed = [&](int object, int item, int none) {
        const uint32_t at = SlotObject(12 * id + object);
        return at && S16(at + 2) != (item < 0 ? none : item);
    };
    const int bare = S16(record + kLooks + 22);  // the hands that go with the torso
    if (changed(kHandsObject, S16(record + kLooks + 8), bare < 0 ? kNoHands : bare))
        bus_write_u16(SlotObject(id) + 2, 0xFFFFu);
    const uint32_t legs = SlotObject(12 * id + 19);
    if (legs && changed(kFeetObject, S16(record + kLooks + 10), kNoFeet))
        bus_write_u16(legs + 2, 0xFFFFu);
}

void SwapPart(int id, uint32_t part, uint32_t* data, uint32_t* size) {
    Place place;
    const uint32_t record = Record(id);
    if (!record || *size > 0x10000u || !PlaceOf(id, int(part), &place) ||
        !nds_bus_map_title_ram(kRam, kRamSize) || !Rom().ok())
        return;
    const Look look = ReadLook(record);
    const Bytes donor = part == kTorso || part == kLegs ? ReadRam(*data, *size) : Bytes{};
    const bool field = FieldWeapon(Rom(), look, false);
    Model m, other;
    uint32_t made = 0;
    if (!Make(Rom(), int(part), look, donor, field, kPage, &m) || !Store(place, &m, &made)) {
        std::fprintf(stderr, "[dq9-models] party %d: part %u keeps its field model\n", id, part);
        return;
    }
    const uint32_t file = place.file + kHeader;
    if (part == kWeapon) {
        // The game makes room for as many joints and materials as the model
        // says: for those of the battle's model too. Then Dq9DetailedWeapon
        // puts the right one there, before it is drawn.
        for (uint32_t i = 0; i < kHeader; i += 4) bus_write_u32(place.file + i, 0);
        if (!field && Make(Rom(), kWeapon, look, {}, true, kPage, &other)) {
            const Bytes b = Write(other);
            for (uint32_t at : {kJoints, kMaterials})
                bus_write_u8(file + at, std::max<uint8_t>(bus_read_u8(file + at), b[at]));
        }
    }
    *data = file;
    *size = made;
    std::fprintf(stderr, "[dq9-models] party %d: part %u at 0x%08X, 0x%X bytes\n", id, part, file,
                 made);
}

}  // namespace detailed

using namespace detailed;

// 0x02035A3C entry, an object is about to be drawn (r0). A party member's
// weapon gets the model for where it is, and its place in the hand of a
// detailed body.
NDS_TITLE_HOOK void Dq9DetailedWeapon(uint32_t* r0) {
    int id = 0;
    while (id < int(kParty) && SlotObject(12 * id + kWeaponObject) != *r0) ++id;
    if (id == int(kParty) || !*r0 || !IsDetailed(*r0) || !IsDetailed(SlotObject(id))) return;
    const uint32_t record = Record(id), model = bus_read_u32(*r0 + 8);
    Place place;
    if (!record || !PlaceOf(id, kWeapon, &place) || !Rom().ok()) return;
    const Look look = ReadLook(record);
    // While another weapon is loading this one is still the old one.
    if (look.items[7] != S16(*r0 + 2)) return;
    const bool field = FieldWeapon(Rom(), look, dq9::InBattle());
    const uint32_t shown = field ? kField : kDetailed;
    if (bus_read_u32(place.file + kShown) != shown) {
        Model m;
        uint32_t size = 0;
        if (!Make(Rom(), kWeapon, look, {}, field, kPage, &m) || !Store(place, &m, &size)) return;
        bus_write_u32(place.file + kShown, shown);
        bus_write_u32(model + 96, size);
        bus_write_u16(model + 162, 0xFFFFu);  // its opacity: set again
    }
    // The model keeps where its file's TEX0 is (0x0207E45C), which is not the same
    // in the two files. The field loads the textures again from there after a
    // battle (0x0218F80C): from the other file's place it read any sizes, and for
    // some weapons (item 0x5081) the SDK's DMA check halted the game.
    const uint32_t file = place.file + kHeader;
    bus_write_u32(model + 88, file + bus_read_u32(file + kTexSection));

    // Its place (+68) and size (+92). What is not what was left there is new.
    bool same = true;
    for (uint32_t k = 0; k < 3; ++k)
        same &= bus_read_u32(*r0 + 68 + 4 * k) == bus_read_u32(place.file + kOurAt + 4 * k);
    if (!same || !bus_read_u32(place.file + kOurSize))
        for (uint32_t k = 0; k < 3; ++k)
            bus_write_u32(place.file + kGameAt + 4 * k, bus_read_u32(*r0 + 68 + 4 * k));
    if (bus_read_u16(*r0 + 92) != bus_read_u32(place.file + kOurSize))
        bus_write_u32(place.file + kGameSize, bus_read_u16(*r0 + 92));

    const int joint = S16(*r0 + 146);
    double at[3];
    for (uint32_t k = 0; k < 3; ++k)
        at[k] = int32_t(bus_read_u32(place.file + kGameAt + 4 * k)) / 4096.0;
    WeaponPlace(look, field, joint == kLeftArm || joint == kRightArm, joint == kLeftArm, at);
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t v = uint32_t(int32_t(std::lround(at[k] * 4096.0)));
        bus_write_u32(place.file + kOurAt + 4 * k, v);
        bus_write_u32(*r0 + 68 + 4 * k, v);
    }
    const double size = double(bus_read_u32(place.file + kGameSize)) * (field ? kRise : 1.0);
    const uint32_t fx = uint32_t(std::lround(size)) & 0xFFFFu;
    bus_write_u32(place.file + kOurSize, fx);
    for (uint32_t k = 0; k < 3; ++k) bus_write_u16(*r0 + 92 + 2 * k, uint16_t(fx));
}
