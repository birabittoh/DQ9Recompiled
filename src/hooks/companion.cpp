// The companion app (the runner's companion.h; docs/companion.md): what the
// game reports to it.
//
// * Blob "save": the save slot the player has, from its start (28644 bytes,
//   so a blob offset is the save docs' "slot + x"). The app decodes it.
//   Taken from the cartridge image when the runner loads it and each time a
//   save is written to disk (title_save.h's observer): the slot whose bytes
//   changed, else the first one with a good checksum.
// * The location, about ten times a second: the map (the u16 at 0x020FB3F0,
//   the map manager's first field) and the party leader's position and
//   facing. The field map's step (0x02024528) reads them from the entity
//   0x0200FDEC returns: *(ctx + 8 + 4 * u8 ctx+0x397C), ctx the main loop's
//   context 0x020F33D8, with fx32 x, y, z at +0x44, +0x48, +0x4C and the
//   facing at +0x54 (fx12 radians: 0x02024528 turns it into degrees with
//   180 / pi). x and z go out in world units (fx32 / 4096), the atlas'.
//   In the sky (area 10100) the leader rides hidden at the Starflight
//   Express's place and turns with the stick at once: the facing sent there
//   is the train's own (entity 202, 0x0200FFE0), which 0x020ADABC turns a
//   little each frame.
//
// * Between saves, the save blob is kept up to date from RAM, once a second:
//   the sections the save builder (0x020A9EC8) copies as they are (kLive),
//   including the treasure maps (with the builder's flag mask), over the last
//   saved slot, with its checksum made again. The characters (skills, points,
//   levels, HP...) are made as the builder does (party_record.h).
//   Nothing goes out while nothing changes.
// * Blob "mac": the MAC the save's DQVC stock is picked by (dqvc_mac.h), for
//   the app's DQVC calendar. Only in play, when the save's own is known.
// * Blob "battle", twice a second while a battle runs (dq9::BattleSetUp), then
//   cleared: the monsters and this player's own party (SavedMember), from the
//   fighter pointers at ctx + 8 (ids 0-3 the party, other players included,
//   192 + n the monsters; 0x0200FE78's flag 0x80 at +0).
//   A monster's species is its mon_btldata record's id (the record at
//   fighter + 328, u16 0x8000 | id at +0). The rest is the battle stats at
//   fighter + 312 (docs/re/battle.md): HP, MP, max HP, max MP at +0..+6, the
//   status words +20, +24, +34, the tension +36, the letter +37 (1 = A), the
//   Coup de Grace byte +59 and the stages +88. Layout below (BattleBlob).
// * Blob "grotto" while the party is in a grotto (areas 40001-41999, its floors
//   and its boss's), then cleared: the 28-byte record of its treasure map, in
//   the save's layout (rank at +23, seed at +26), which the grotto's info keeps
//   at ctx + 25680. The app makes the floors from it and shows the party there.
//   After it, for the app's chests and their timer (GrottoBlob): the floor's
//   chests, only with the Chest contents setting on, and the moment the clock
//   they are drawn by was at 0. That clock (0x020105B8) is the whole seconds of
//   the OS ticks now less those of the stamp at ctx + 1000.
// * Relayed document "monsters", once: the monsters a mod adds to the Defeated
//   Monster List with their data (monster_report.h). The pack is the same for
//   every player and only knows the original game's; what a game adds, the app
//   has from that game, and the server never stores it. None: it is told so.
// * Cloud save (the runner's nds_companion_save_*): the save goes into play
//   when the leader reaches the field from the title (as for "played"). When
//   the server has another save the player is asked which one to play, only
//   while the game is at the boot screens or the title, where the reset that
//   follows loses nothing.
// * Goal "played" (a per_day milestone of the pack): a save loaded, that is
//   the leader on a field map for 3 s after the title, reported with the
//   local day number. The server keeps one event a day and asks for a
//   screenshot of it, the day's reward.
//
// The frontend thread reads guest memory while the game runs, so a map id is
// only taken once two readings agree (as the presence does), and a live
// blob once two readings a second apart do.
#if NDS_COMPANION

#include <rcomp/rcomp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include "chest_labels.h"
#include "close_prompt.h"
#include "companion.h"
#include "dq9_scene.h"
#include "io.h"
#include "lang.h"
#include "sjis.h"
#include "title_hooks.h"
#include "title_save.h"

#include "map_names.generated.h"
#include "monster_report.h"
#include "party_record.h"
#include "dqvc_mac.h"
#include "save_blocks.h"
#include "save_image.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t kBlobSize = 28644;
constexpr uint32_t kCtx = 0x020F33D8u;
constexpr uint32_t kCtxEntities = kCtx + 8u;
constexpr uint32_t kCtxLeader = kCtx + 0x397Cu;  // u8, an entity index
constexpr uint32_t kEntities = 233u;              // 0x0200FD80's bound
constexpr uint16_t kEntityLive = 0x0800u;
constexpr uint32_t kEntityX = 0x44u, kEntityZ = 0x4Cu, kEntityAngle = 0x54u;
constexpr uint32_t kMapId = 0x020FB3F0u;
constexpr uint16_t kSkyMap = 10100u;
constexpr uint32_t kTrain = 202u;  // the Starflight Express's entity index
constexpr auto kSamplePeriod = std::chrono::milliseconds(100);
constexpr auto kLivePeriod = std::chrono::seconds(1);
constexpr uint32_t kInventory = kCtx + 10756u;  // 0x02010838
constexpr uint32_t kStory = 0x02108844u;         // 0x0205EC44
constexpr uint32_t kQuests = 0x02109418u;        // 0x02094D7C
constexpr uint32_t kMapManager = 0x020FB3F0u;    // 0x02012FF4
constexpr uint32_t kFirst = 136u;  // the first section's place in the slot
// Treasure maps: u16 count and 99 x 28-byte records at ctx + 25844, the same
// layout at slot + 24204. The builder clears bit 5 of each used record's
// flags byte (0x020A6070); the rest is a plain copy.
constexpr uint32_t kMaps = kCtx + 25844u;  // 0x020F98CC
constexpr uint32_t kMapsAt = 24204u;
constexpr uint32_t kMapRecords = 99u;
constexpr uint32_t kMapBytes = 28u;
constexpr uint32_t kGrottoMap = kCtx + 25680u;  // the grotto the party is in

// {slot offset, RAM address, bytes}: what 0x020A9EC8 copies unchanged.
struct LiveSection {
    uint32_t at, from, size;
};
constexpr LiveSection kLive[] = {
    {kFirst + 7516u, kInventory, 468u},           // bag
    {kFirst + 11016u, kInventory + 3588u, 296u},  // key items
    {kFirst + 11312u, kInventory + 3948u, 4u},    // gold
    {kFirst + 11316u, kInventory + 3944u, 4u},    // bank
    {kFirst + 11320u, kInventory + 3952u, 4u},
    {kFirst + 11324u, kInventory + 3956u, 4u},
    {11580u, kCtx + 23740u, 4u},   // number of the story's summary
    {11584u, kStory, 819u},  // story flags (0x020A99E0's copy) and more
    {12404u, kQuests, 160u},         // accepted quests, once cleared
    {12564u, kQuests + 376u, 816u},  // their dates
    {13380u, kCtx + 23770u, 1u},
    {13384u, kCtx + 23772u, 400u},   // gathering spots
    {13784u, kCtx + 30192u, 1232u},  // bestiary
    {15016u, kCtx + 31424u, 948u},   // alchemy
    {15964u, kCtx + 29956u, 236u},   // accolades, battle records
    {16200u, kMapManager + 2112u, 3480u},
    {23176u, kCtx + 24448u, 512u},
    {23688u, kCtx + 24960u, 512u},
    {24200u, kCtx + 24444u, 4u},
    {26980u, kCtx + 22172u, 124u},
    {27132u, kCtx + 29180u, 708u},
    {27840u, kCtx + 24172u, 272u},
};

// Where the ship is moored, {slot offset, offset in the map manager, bytes}:
// area, landing spot, 1 while the party is aboard. The builder takes them from
// kOwnShip further on in someone else's world (0x0202C550: the comm object's
// first word is set and this machine's player index is not 0), whose ship the
// first ones are. Its place at sea is left out: it changes as it sails.
constexpr LiveSection kShip[] = {
    {11492u, 10118u, 2u}, {11494u, 10116u, 2u}, {11516u, 10120u, 1u}};
constexpr uint32_t kOwnShip = 36u;
constexpr uint32_t kComm = 0x020FEFECu;
constexpr uint32_t kPlayerIndex = 0x021015A0u;  // u16

bool InMainRam(uint32_t address, uint32_t size) {
    return address >= 0x02000000u && address + size <= 0x02400000u;
}

const char* MapName(uint16_t id) {
    const auto* end = std::end(dq9::kMapNames);
    const auto* it = std::lower_bound(
        std::begin(dq9::kMapNames), end, id,
        [](const dq9::MapName& m, uint16_t key) { return m.id < key; });
    return it != end && it->id == id ? it->name : nullptr;
}

// ---- Save blob ------------------------------------------------------------

struct SaveState {
    std::mutex mutex;
    std::vector<uint8_t> image;  // the last image seen
    std::vector<uint8_t> saved;  // the slot as last saved
    std::vector<uint8_t> blob;   // waiting for the client
    bool pending = false;
};

SaveState& save_state() {
    static SaveState s;
    return s;
}

// After the slot, the block with the monsters the game has no room for
// (extra_monsters.cpp), as the save file has it. Not the others: a blob has a
// limit, they have none.
constexpr char kExtraBlock[] = "dq9.bestiary";

std::vector<uint8_t> Extra(const std::vector<uint8_t>& block) {
    if (block.empty()) return {};
    return nds_save_blocks_encode({{kExtraBlock, block}});
}

// Slot 0 carries the "DRAGON QUEST IX" marker; a quick save (the writer at
// 0x020AAD2C with its quick flag, which leaves slot 0 as it was) writes only
// slot 1's body, without that marker. The game's loader checks the header at
// +16 and the CRC, not the marker (0x020A9508), so accept a slot either way.
bool SlotGood(const uint8_t* slot, int index) {
    using namespace dq9::save;
    return (index != 0 ||
            std::memcmp(slot, kMarker, kMarkerSize) == 0) &&
           Crc32(slot + 20, 16) == ReadU32(slot + 16) &&
           Crc32(slot + 136, 28508) == ReadU32(slot + 132);
}

// Hands the blob to the client; kept for the next tick when it is not
// running yet (the image is loaded before the client starts).
void Publish(SaveState& s) {
    if (!s.pending) return;
    if (rcomp_set_blob("save", s.blob.data(), s.blob.size()) == RCOMP_OK)
        s.pending = false;
}

void OnSave(const uint8_t* image, size_t size) {
    using dq9::save::kSlot;
    if (size < 2 * kSlot) return;
    SaveState& s = save_state();
    std::lock_guard<std::mutex> lock(s.mutex);
    int pick = -1;
    if (s.image.size() >= 2 * kSlot)
        for (int i = 0; i < 2 && pick < 0; ++i)
            if (std::memcmp(image + i * kSlot, s.image.data() + i * kSlot,
                            kBlobSize) != 0 &&
                SlotGood(image + i * kSlot, i))
                pick = i;
    if (pick < 0)
        for (int i = 0; i < 2 && pick < 0; ++i)
            if (SlotGood(image + i * kSlot, i)) pick = i;
    s.image.assign(image, image + size);
    if (pick < 0) return;
    const uint8_t* slot = image + size_t(pick) * kSlot;
    s.saved.assign(slot, slot + kBlobSize);
    NdsSaveBlocks blocks;
    nds_save_blocks_decode(image + 2 * kSlot, size - 2 * kSlot, &blocks);
    const std::vector<uint8_t> extra = Extra(blocks[kExtraBlock]);
    s.blob = s.saved;
    s.blob.insert(s.blob.end(), extra.begin(), extra.end());
    s.pending = true;
    std::fprintf(stderr, "[companion] save slot %d\n", pick);
    Publish(s);
}

// ---- Location -------------------------------------------------------------

struct Sample {
    uint16_t map = 0;
    double x = 0, z = 0, heading = 0;
};

// The leader on the field, or false (title, loading, no field).
bool Read(Sample* out) {
    if (bus_read_u8(kCtx + 4u) == 6u) return false;  // boot and title
    const uint32_t index = bus_read_u8(kCtxLeader);
    if (index >= kEntities) return false;
    const uint32_t entity = bus_read_u32(kCtxEntities + 4u * index);
    if (!InMainRam(entity, 0x60u) || !(bus_read_u16(entity) & kEntityLive))
        return false;
    out->map = bus_read_u16(kMapId);
    if (!out->map) return false;
    out->x = static_cast<int32_t>(bus_read_u32(entity + kEntityX)) / 4096.0;
    out->z = static_cast<int32_t>(bus_read_u32(entity + kEntityZ)) / 4096.0;
    uint32_t facing = entity;
    if (out->map == kSkyMap) {
        const uint32_t train = bus_read_u32(kCtxEntities + 4u * kTrain);
        if (InMainRam(train, 0x60u)) facing = train;
    }
    out->heading =
        static_cast<int32_t>(bus_read_u32(facing + kEntityAngle)) / 4096.0;
    return std::isfinite(out->x) && std::isfinite(out->z) &&
           std::isfinite(out->heading);
}

// The last saved slot with what RAM holds now; false without a save or a party.
bool LiveBlob(std::vector<uint8_t>* out) {
    {
        SaveState& s = save_state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.saved.size() != kBlobSize) return false;
        *out = s.saved;
    }
    for (const LiveSection& l : kLive)
        for (uint32_t i = 0; i < l.size; ++i)
            (*out)[l.at + i] = bus_read_u8(l.from + i);
    // Not all in place (a load, a change of party): what was sent stays.
    if (!dq9::party::Write(out->data() + kFirst)) {
        static bool told = false;
        if (!told) std::fprintf(stderr, "[companion] the party is not all there yet\n");
        told = true;
        return false;
    }
    const uint32_t maps = std::min<uint32_t>(bus_read_u16(kMaps), kMapRecords);
    (*out)[kMapsAt] = static_cast<uint8_t>(maps);
    (*out)[kMapsAt + 1u] = static_cast<uint8_t>(maps >> 8);
    for (uint32_t i = 0; i < kMapRecords; ++i) {
        const uint32_t at = kMapsAt + 2u + i * kMapBytes;
        const uint32_t from = kMaps + 2u + i * kMapBytes;
        for (uint32_t j = 0; j < kMapBytes; ++j)
            (*out)[at + j] = bus_read_u8(from + j);
        if (i < maps) (*out)[at] &= ~0x20u;
    }
    const bool guest = bus_read_u32(kComm) && bus_read_u16(kPlayerIndex);
    for (const LiveSection& l : kShip)
        for (uint32_t i = 0; i < l.size; ++i)
            (*out)[l.at + i] = bus_read_u8(
                kMapManager + (guest ? kOwnShip : 0u) + l.from + i);
    const uint32_t crc = dq9::save::Crc32(out->data() + 136, 28508);
    for (int i = 0; i < 4; ++i)
        (*out)[132 + i] = static_cast<uint8_t>(crc >> (8 * i));
    std::vector<uint8_t> block;
    nds_title_save_block_get(kExtraBlock, &block);
    const std::vector<uint8_t> extra = Extra(block);
    out->insert(out->end(), extra.begin(), extra.end());
    return true;
}

void TickLive(const Clock::time_point now, bool in_game) {
    static Clock::time_point next{};
    static std::vector<uint8_t> last;
    if (now < next) return;
    next = now + kLivePeriod;
    uint8_t mac[6];
    if (in_game && dq9::DqvcMac(mac)) rcomp_set_blob("mac", mac, sizeof mac);
    std::vector<uint8_t> blob;
    if (!in_game || !LiveBlob(&blob)) {
        last.clear();
        return;
    }
    // Two readings a second apart that agree: no section was being written.
    if (blob == last) {
        SaveState& s = save_state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.blob != blob) {
            s.blob = blob;
            s.pending = true;
        }
    }
    last = std::move(blob);
}

// ---- Battle ----------------------------------------------------------------

// Header: u8 version (1), u8 fighters, u16 0. Then per fighter, 28 bytes:
// u8 id (the party's as in the save), u8 letter, u16 species (0 for the party),
// u16 HP, MP, max HP, max MP, u32 stats +20, u32 +24, u16 +34, u8 +36, u8 +59,
// u32 +88.
constexpr uint8_t kBattleVersion = 1;
constexpr size_t kFighterBytes = 28;
constexpr uint32_t kFighterStats = 312u, kFighterRecord = 328u;
constexpr uint16_t kFighterLive = 0x80u;
constexpr uint32_t kFirstMonster = 192u;
constexpr auto kBattlePeriod = std::chrono::milliseconds(500);

void Put16(std::vector<uint8_t>* out, uint32_t v) {
    out->push_back(static_cast<uint8_t>(v));
    out->push_back(static_cast<uint8_t>(v >> 8));
}
void Put32(std::vector<uint8_t>* out, uint32_t v) {
    Put16(out, v);
    Put16(out, v >> 16);
}

// A party fighter's id as the save has it, or -1 for another player's. Fighters
// 0-3 may each be another player: this one's are the ids at ctx + 22296
// (0x02191234 makes the list again as players come and go). A guest (own id
// not 0, ctx + 940) is alone in the save, as id 0 (0x020A9EC8).
int SavedMember(uint32_t id) {
    const uint32_t own = bus_read_u32(kCtx + 940u);
    if (own) return id == own ? 0 : -1;
    const uint32_t count = std::min<uint32_t>(bus_read_u8(kCtx + 22300u), 4u);
    for (uint32_t i = 0; i < count; ++i)
        if (bus_read_u8(kCtx + 22296u + i) == id) return static_cast<int>(id);
    return -1;
}

// The monsters and this player's own fighters now, or false when there is no
// battle (or no monster yet).
bool BattleBlob(std::vector<uint8_t>* out) {
    if (!dq9::BattleSetUp() || bus_read_u8(kCtx + 4u) == 6u) return false;
    out->assign({kBattleVersion, 0, 0, 0});
    int monsters = 0;
    for (uint32_t id = 0; id < kEntities; ++id) {
        if (id == 4u) id = kFirstMonster;
        const int sent = id < kFirstMonster ? SavedMember(id) : static_cast<int>(id);
        if (sent < 0) continue;
        const uint32_t fighter = bus_read_u32(kCtxEntities + 4u * id);
        if (!InMainRam(fighter, kFighterRecord + 4u) ||
            !(bus_read_u16(fighter) & kFighterLive))
            continue;
        const uint32_t stats = bus_read_u32(fighter + kFighterStats);
        if (!InMainRam(stats, 92u)) continue;
        uint32_t species = 0;
        if (id >= kFirstMonster) {
            const uint32_t record = bus_read_u32(fighter + kFighterRecord);
            if (!InMainRam(record, 2u)) continue;
            const uint32_t word = bus_read_u16(record);
            if (!(word & 0x8000u)) continue;
            species = word & 0x7FFFu;
            ++monsters;
        }
        out->push_back(static_cast<uint8_t>(sent));
        out->push_back(id >= kFirstMonster ? bus_read_u8(stats + 37u) : 0);
        Put16(out, species);
        for (uint32_t at = 0; at < 8u; at += 2u) Put16(out, bus_read_u16(stats + at));
        Put32(out, bus_read_u32(stats + 20u));
        Put32(out, bus_read_u32(stats + 24u));
        Put16(out, bus_read_u16(stats + 34u));
        out->push_back(bus_read_u8(stats + 36u));
        out->push_back(bus_read_u8(stats + 59u));
        Put32(out, bus_read_u32(stats + 88u));
        ++(*out)[1];
    }
    return monsters > 0 && out->size() == 4u + kFighterBytes * (*out)[1];
}

void TickBattle(Clock::time_point now) {
    static Clock::time_point next{};
    // The server keeps the last one: a run that ended in a battle left it
    // there, so the first tick clears it.
    static bool shown = true;
    if (now < next) return;
    next = now + kBattlePeriod;
    std::vector<uint8_t> blob;
    if (BattleBlob(&blob)) {
        // Equal bytes are no change to the client: a quiet round sends nothing.
        shown = rcomp_set_blob("battle", blob.data(), blob.size()) == RCOMP_OK;
    } else if (shown && rcomp_clear_blob("battle") == RCOMP_OK) {
        shown = false;
    }
}

// ---- Grotto ----------------------------------------------------------------

// OS_GetTick (0x020C8D6C) is this count of a 16-bit timer's overflows and the
// timer, at 33513984 / 64 a second. The count alone moves every 0.125 s, and
// reading the timer's register from this thread would move it on.
constexpr uint32_t kTickCount = 0x02111640u;
constexpr uint32_t kClockStamp = kCtx + 1000u;  // u64, in ticks
constexpr uint64_t kTicksPerSecond64 = 33513984u;  // times 64
constexpr uint32_t kKeyInput = 0x04000130u;  // low while held
constexpr uint16_t kKeyB = 2u;

int64_t UnixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// The Unix time in ms at which the chests' clock was at 0, or 0 while unknown.
// It stays the same as long as the game runs at its speed, so it is only given
// anew once it has moved by kClockSlack (the stamp set again, a pause, fast
// forward), at most once a second.
class GrottoClock {
public:
    // Once per host frame: the count's steps give the time to a frame.
    void Tick(Clock::time_point now) {
        const uint32_t count = bus_read_u32(kTickCount);
        const bool stepped = count == count_ + 1u;
        count_ = count;
        if (!stepped) return;
        const uint64_t stamp = bus_read_u32(kClockStamp) |
                               uint64_t{bus_read_u32(kClockStamp + 4u)} << 32;
        const uint64_t ticks = uint64_t{count} << 16;
        if (!stamp || stamp > ticks) {
            last_ = 0;
            return;
        }
        // The game takes whole seconds of each before it subtracts them.
        const uint64_t from = (stamp << 6) / kTicksPerSecond64;
        const int64_t zero = UnixMs() - static_cast<int64_t>(
                                            (ticks << 6) * 1000u / kTicksPerSecond64 -
                                            from * 1000u);
        // Two steps that agree: the stamp was not being written.
        const bool agreed = last_ && std::llabs(zero - last_) < kClockSlack;
        last_ = zero;
        if (!agreed || (zero_ && (std::llabs(zero - zero_) <= kClockSlack ||
                                  now - given_ < std::chrono::seconds(1))))
            return;
        zero_ = zero;
        given_ = now;
    }
    int64_t zero() const { return zero_; }

private:
    static constexpr int64_t kClockSlack = 250;
    uint32_t count_ = 0;
    int64_t last_ = 0, zero_ = 0;
    Clock::time_point given_{};
};

GrottoClock& grotto_clock() {
    static GrottoClock clock;
    return clock;
}

bool SameChests(const std::vector<Dq9GrottoChest>& a, const std::vector<Dq9GrottoChest>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const Dq9GrottoChest& x, const Dq9GrottoChest& y) {
                          return x.closed == y.closed && x.holds == y.holds && x.value == y.value;
                      });
}

// A line in the log each time the closed chests hold something else: what the
// clock said, and how long after the last press of B, which closes a menu.
// Once per host frame.
void LogChests() {
    static std::vector<Dq9GrottoChest> last, told;
    static int64_t since = 0, pressed = 0;
    static uint16_t keys = 0xFFFFu;
    static uint16_t told_map = 0;
    const int64_t wall = UnixMs();
    const uint16_t held = bus_read_u16(kKeyInput);
    if (!(held & kKeyB) && (keys & kKeyB)) pressed = wall;
    keys = held;
    const uint16_t map = bus_read_u16(kMapId);
    std::vector<Dq9GrottoChest> chests;
    if (map <= 40000u || map >= 41000u || !Dq9ReadGrottoChests(&chests) || chests.empty()) {
        last.clear();
        return;
    }
    if (!SameChests(chests, last)) {
        last = chests;
        since = wall;
        return;  // the next frame must agree
    }
    if (map == told_map && SameChests(chests, told)) return;
    // Opening one is not a draw.
    bool drawn = map != told_map || chests.size() != told.size();
    for (size_t i = 0; !drawn && i < chests.size(); ++i)
        drawn = chests[i].closed && (chests[i].holds != told[i].holds || chests[i].value != told[i].value);
    told = chests;
    told_map = map;
    if (!drawn) return;
    const int64_t zero = grotto_clock().zero();
    std::string text;
    for (const Dq9GrottoChest& c : chests)
        text += " " + std::to_string(c.holds) + ":" + std::to_string(c.value) + (c.closed ? "" : "(open)");
    std::fprintf(stderr, "[companion] grotto seed %04X floor %u chests at t=%.2f, %.2f s after B:%s\n",
                 bus_read_u16(kGrottoMap + 26u), map % 20u, zero ? (since - zero) / 1000.0 : -1.0,
                 pressed ? (since - pressed) / 1000.0 : -1.0, text.c_str());
}

// The map's record, then: u8 version (1), u8 floor (0 the boss's), u8 chests,
// u8 flags (bit 0: the clock is known), i64 the clock's zero in Unix ms, and
// per chest u8 opened, u8 Dq9ChestHolds, u16 value. Nothing here may move by
// itself: equal bytes are not sent.
constexpr uint8_t kGrottoVersion = 1;

std::vector<uint8_t> GrottoBlob(uint16_t map) {
    // As two readings agree on them; while the floor's memory is another's (a
    // menu, a battle), what they were.
    static std::vector<Dq9GrottoChest> last, chests;
    static uint16_t chests_map = 0;
    if (chests_map != map) {
        chests_map = map;
        chests.clear();
        last.clear();
    }
    const bool floor = map < 41000u;
    std::vector<Dq9GrottoChest> now;
    if (floor && Dq9ReadGrottoChests(&now)) {
        if (SameChests(now, last)) chests = now;
        last = std::move(now);
    }
    std::vector<uint8_t> out(kMapBytes);
    for (uint32_t i = 0; i < kMapBytes; ++i) out[i] = bus_read_u8(kGrottoMap + i);
    const bool tell = Dq9ChestContents();
    const int64_t zero = grotto_clock().zero();
    out.push_back(kGrottoVersion);
    out.push_back(floor ? static_cast<uint8_t>(map % 20u) : 0);
    out.push_back(tell ? static_cast<uint8_t>(chests.size()) : 0);
    out.push_back(zero ? 1 : 0);
    Put32(&out, static_cast<uint32_t>(zero));
    Put32(&out, static_cast<uint32_t>(static_cast<uint64_t>(zero) >> 32));
    if (tell)
        for (const Dq9GrottoChest& c : chests) {
            out.push_back(c.closed ? 0 : 1);
            out.push_back(static_cast<uint8_t>(c.holds));
            Put16(&out, c.value);
        }
    return out;
}

// `map` as two readings agree on it.
void TickGrotto(uint16_t map) {
    // As in TickBattle: the last run may have ended in one.
    static bool shown = true;
    if (map > 40000u && map < 42000u) {
        const std::vector<uint8_t> blob = GrottoBlob(map);
        shown = rcomp_set_blob("grotto", blob.data(), blob.size()) == RCOMP_OK || shown;
    } else if (shown && rcomp_clear_blob("grotto") == RCOMP_OK) {
        shown = false;
    }
}

// ---- Added monsters --------------------------------------------------------

// All blobs together have 128 KiB: what the save and a battle leave.
constexpr size_t kMonstersMax = 90u * 1024u;

void TickMonsters() {
    static bool done = false;
    if (done) return;
    static const std::string report = dq9::MonsterReport(kMonstersMax);
    done = (report.empty() ? rcomp_clear_relay("monsters")
                           : rcomp_set_relay("monsters", report.data(),
                                             report.size())) == RCOMP_OK;
}

// ---- A day played ----------------------------------------------------------

// Days since 1970-01-01 in local time (the day the server files the goal under).
int64_t LocalDay() {
    const std::time_t now = std::time(nullptr);
    std::tm t{};
#ifdef _WIN32
    if (localtime_s(&t, &now) != 0) return 0;
#else
    if (!localtime_r(&now, &t)) return 0;
#endif
    int64_t y = t.tm_year + 1900;
    const int64_t m = t.tm_mon + 1, d = t.tm_mday;
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

// Once per day and run: the first time the field follows the title. The
// leader is there while the loading screen still shows, and the server asks
// for the day's screenshot as soon as it hears of it: the field must have
// lasted kPlayedSettle first.
constexpr auto kPlayedSettle = std::chrono::seconds(3);

void TickPlayed(Clock::time_point now, bool on_field) {
    static bool from_title = true;
    static int64_t reported = 0;
    static Clock::time_point field_since{};
    // The client keeps its state on disk and sends it all again when it
    // starts: a day still there from the last run would be news then, at the
    // title, if the server had not heard of it. Cleared before that sync.
    static bool cleared = false;
    if (!cleared) cleared = rcomp_set_milestone("played", 0, 0) == RCOMP_OK;
    // Loaded from the title once per run of it (the cloud save's claim).
    static bool in_play = false;
    if (bus_read_u8(kCtx + 4u) == 6u) from_title = true, in_play = false;
    if (!on_field) field_since = {};
    else if (field_since == Clock::time_point{}) field_since = now;
    if (!on_field || !from_title || now - field_since < kPlayedSettle) return;
    if (!in_play) {
        in_play = true;
        nds_companion_save_in_play();
    }
    const int64_t day = LocalDay();
    if (day > 0 && day != reported) {
        // Refused (the client not ready): tried again on the next sample.
        if (rcomp_set_milestone("played", 1, static_cast<int>(day)) != RCOMP_OK)
            return;
        reported = day;
        std::fprintf(stderr, "[companion] played on day %lld\n",
                     static_cast<long long>(day));
    }
    from_title = false;
}

void Tick() {
    {
        SaveState& s = save_state();
        std::lock_guard<std::mutex> lock(s.mutex);
        Publish(s);
    }
    static Clock::time_point next{};
    const Clock::time_point now = Clock::now();
    grotto_clock().Tick(now);
    LogChests();
    if (now < next) return;
    next = now + kSamplePeriod;

    static bool have_last = false;
    static Sample last;
    Sample sample;
    const bool ok = Read(&sample);
    TickMonsters();
    TickLive(now, ok);
    TickBattle(now);
    const bool agreed = ok && have_last && sample.map == last.map;
    have_last = ok;
    last = sample;
    TickPlayed(now, agreed);
    if (!agreed) return;
    TickGrotto(sample.map);
    const std::string map = std::to_string(sample.map);
    const char* name = MapName(sample.map);
    rcomp_set_location_heading(map.c_str(), sample.x, sample.z, sample.heading,
                               name ? name : "");
}

// Boot screens and title: no save in play, a reset loses nothing.
// Not before the question's language is known.
bool AtTitle() { return bus_read_u8(kCtx + 4u) == 6u && dq9::TextLanguageReady(); }

// "2026-12-24 15:04", local time.
std::string SaveTime(int64_t at) {
    const std::time_t time = static_cast<std::time_t>(at);
    const std::tm* tm = std::localtime(&time);
    char text[32] = "";
    if (tm) std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", tm);
    return text;
}

// Which save to play, over the title (res/lang, [cloud_save]).
void AskSave(const NdsCompanionOtherSave& save, NdsClosePrompt* prompt) {
    const uint32_t language = dq9::TextLanguage();
    const auto text = [language](const char* key) {
        const std::string line = dq9::Tr("cloud_save", key, language);
        return language == 6u ? dq9::SjisToUtf8(line) : line;
    };
    const auto dated = [&text](const char* key, const std::string& value) {
        std::string line = text(key);
        const size_t at = line.find("{}");
        if (at != std::string::npos) line.replace(at, 2, value);
        return line;
    };
    prompt->lines.push_back(text(!save.has_local ? "found" : save.older ? "older" : "newer"));
    // The Japanese glyphs are taller: no room for empty lines.
    if (language != 6u) prompt->lines.emplace_back();
    if (save.cloud_at)
        prompt->lines.push_back(dated("cloud", SaveTime(save.cloud_at)) +
                                (save.device.empty() ? "" : " (" + save.device + ")"));
    if (save.local_at) prompt->lines.push_back(dated("here", SaveTime(save.local_at)));
    if (language != 6u) prompt->lines.emplace_back();
    prompt->lines.push_back(text("restart"));
    prompt->confirm = text("load");
    prompt->cancel = text(save.has_local ? "keep" : "not_now");
}

const bool kRegistered = (nds_title_set_save_observer(OnSave),
                          nds_companion_set_tick(Tick),
                          nds_companion_set_save_gate(AtTitle),
                          nds_companion_set_save_prompter(AskSave), true);

}  // namespace

#endif  // NDS_COMPANION
