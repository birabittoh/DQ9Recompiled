// Shared story (Quality of life > Shared story, [title] shared_story in
// settings.toml, off by default) and red chests for guests.
//
// The story is in the flag object at 0x02108844 (0x0205EC44), 819 bytes saved:
//   +0    five story lines of 28 bytes: chapter, step, sub-step (u8), local
//         flags (4 bytes at +3), counters (4 u16 at +8), and a second set
//         of both (+16, +20)
//   +140  flags, bit n of the array (0x0206DF7C sets, 0x0206DFC0 reads)
//   +716  the quests' states, 4 bits each: 0-1 the state (2 accepted, 3
//         completed), 2 heard of, 3 downloaded; the state is the host's from
//         174 on
//   +818  the current story line
// and after it a copy of the story part (+820 lines, +960 flags 0..527,
// +1036 quests 174..203) where the host's changes arrive (message 0x9B) until
// 0x0206E568 takes them, when +1028 or +1032 is set.
//
// A guest joining gets the first 253 bytes of the host's object (lines and
// flags 0..903, 0x021CDCCC) and all the quests, and plays the host's story.
// Its own save keeps its own story: a guest's save writes only flags 2808..4511
// of the object, and leaving loads the rest back from the save (0x020ABD30).
//
// With the host's setting on, both places give the guest what changed during
// the visit instead. The object is copied when the join is done; at a save or
// on leaving, the guest's own story in the save image takes what differs from
// that copy. Only a guest whose own story is at a point the host was at during
// the visit gets it: one far behind does not skip chapters, one ahead does not
// go back.
//
// The story's scenes. The host tells everybody on its map about a scene it
// starts (message 0x8E, 0x021CD6D8), but only one whose header says so (the
// scene task's +18); a guest starting one plays it alone, and the host's story
// stays behind. With the host's setting on, every scene of chapters 1 to 18 is
// shared, and one a guest starts goes to everybody too, with the byte that has
// any player's message taken (+14). The host drops it while it is busy or on
// another map: a guest whose story got ahead of the host's asks again until
// the host has played it.
//
// Red chests (flags 530..829) were the host's alone: guests got its flags, and
// a message when they tried one. With the host's setting on, every player has
// their own, as with the blue ones: a guest has its flags in the host's world,
// opens the chests, and has them saved; nobody's opening counts for the
// others. The host's setting can arrive after the join, so both sets of flags
// are kept, and the object has the one that applies.
//
// Quests are the same: with the host's setting on, a guest has its own quests'
// states and flags there, and is offered, starts and finishes them as the host
// would, also those its own story has not come to. Only the six quests that
// carry the story after the ending (kWorldQuests) stay the host's and are kept
// as the story is. The game takes a guest's quests below 174 for not there, and
// the triggers of many run for the host alone: those of a quest of its own run
// for a guest as for a host.
// Most who have a quest first have a line for guests, which sends them away: it
// is left out.
//
// The story's items go to the host alone (fyggs, keys, a few rewards). A guest
// that keeps the story gets what its new place and flags say it would have.
//
// Treasure maps: beating the boss of the host's map marks it as cleared for
// the host alone. With the host's setting on, a guest that fought gets a copy
// of the map, cleared by itself, or has its own copy marked. What the game
// tells guests of the map lacks who found it and where, so the host's message
// carries its record.
//
// A legacy boss asks whether to give it the battle's experience, for a level
// more. Only the player who started the battle was asked. With the host's
// setting on everybody is, each for its own experience and its own copy of the
// map. All machines must add the same experience, as each simulates the next
// battle itself, so the answers go to everybody in the game's own message of
// the experience (106, with kMark in its flag), and nobody adds any before all
// have answered. A player who will answer says so on getting the experience:
// one who does not, with an older build, is not waited for.
//
// A guest is told in the chat's lines, on its screen alone, whether the visit
// moves its own story forward: on joining, once a host behind it catches up, and
// on leaving. The host is told when a guest arrives. A line waits for the field to
// be on screen: joining and leaving end while it is still black.
#include "shared_story.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "battle_multipliers.h"
#include "close_prompt.h"
#include "dq9_scene.h"
#include "io.h"
#include "lang.h"
#include "net/netplay_chat.h"
#include "quest_limit.h"
#include "sjis.h"
#include "title_hooks.h"
#include "title_menu.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kSharedStory = {
    "shared_story",
    "Shared story",
    "Guests at your story point progress too.",
    0, 1, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    0,
};

const int kSharedStoryId = nds_title_setting_register(&kSharedStory);

constexpr uint32_t kObject = 0x02108844u;
constexpr uint32_t kSize = 819;
constexpr uint32_t kLines = 5;
constexpr uint32_t kLineSize = 28;
constexpr uint32_t kFlags = 140;
constexpr uint32_t kQuests = 716;
constexpr uint32_t kFirstHostQuest = 174;
constexpr uint32_t kQuestCount = 204;
constexpr uint8_t kAccepted = 2, kCompleted = 3;
constexpr uint32_t kCurrentLine = 818;
// The local flag, of a line in this chapter, of the first treasure map given.
constexpr uint8_t kMapGivenChapter = 19, kMapGiven = 1u << 7;

// The host's changes not taken yet.
constexpr uint32_t kPendingLines = 820;
constexpr uint32_t kPendingFlags = 960;
constexpr uint32_t kPendingFlagBytes = 66;
constexpr uint32_t kPendingA = 1028;
constexpr uint32_t kPendingB = 1032;
constexpr uint32_t kPendingQuests = 1036;
constexpr uint32_t kPendingQuestBytes = 15;

// The object's section of a save: chapter, step, sub-step and one more value
// as u32, then the object.
constexpr uint32_t kSectionObject = 16;
// The part of the object a guest's save writes.
constexpr uint32_t kGuestPart = 491;
// The save image being built, or 0 (0x02075ADC).
constexpr uint32_t kSaveImage = 0x02108DFCu + 4u;

struct Range {
    uint32_t first, end;
};
constexpr Range kChests = {530, 830};
// The story's flags. Left out: 386..479, the gifts of the inn's guests, which
// each player gets; the chests; 1950..2649, pots and blue chests, cleared for
// a visit; 2808 on, which a guest's save has.
constexpr Range kStoryFlags[] = {{0, 386}, {480, 530}, {830, 1950}, {2650, 2808}};
// Those a step of the story sets up, that a guest may lack at the same step
// (not 512..529, the places Zoom goes to).
constexpr Range kStepFlags[] = {{0, 386}, {480, 512}};

// The quests that move the story's place after the ending.
constexpr uint8_t kWorldQuests[] = {174, 175, 183, 192, 193, 198};
// The flags the other quests set, and those of single gifts.
constexpr Range kQuestFlags[] = {
    {76, 77},   {79, 80},   {88, 89},   {112, 116}, {150, 151}, {155, 156},
    {160, 161}, {201, 202}, {219, 220}, {230, 234}, {235, 239}, {244, 245},
    {274, 305}, {306, 307}, {324, 325}, {339, 340}, {342, 349}, {350, 368},
    {369, 372}, {480, 484}};
constexpr uint16_t kGiftFlags[] = {76, 150, 155, 160, 244, 304, 324};

// Title RAM, between inn_guests.cpp's slots and headers (mapped with the same
// base and size): guest state, so that savestates carry it.
constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kVisiting = kRam + 0x800u;  // the copy below is valid
constexpr uint32_t kShared = kRam + 0x804u;    // the host's latest setting
constexpr uint32_t kLeft = kRam + 0x808u;      // just left, see Dq9StoryLeft
constexpr uint32_t kJoined = kRam + 0x810u;    // the object when joining
// The latest scene this machine loaded.
constexpr uint32_t kLastScene = kRam + 0xB50u;
// The latest scene this guest started and told the others about, or 0; its
// maps; the frames since it was sent; whether the next request is this one.
constexpr uint32_t kSentScene = kRam + 0xB54u;
constexpr uint32_t kSentMap = kRam + 0xB58u;
constexpr uint32_t kSentMap2 = kRam + 0xB5Cu;
constexpr uint32_t kSentWait = kRam + 0xB60u;
constexpr uint32_t kSendAgain = kRam + 0xB64u;
constexpr uint32_t kSendAgainFrames = 120;
// What is each player's own during a visit, red chests and quests. Whether the
// guest's was put aside since the session began; whether the setting has been
// on during the visit; the guest's own place in the story when it joined.
constexpr uint32_t kOwnTaken = kRam + 0xB68u;
constexpr uint32_t kHadOwn = kRam + 0xB6Cu;
constexpr uint32_t kOwnPlace = kRam + 0xB70u;
// The record of triggers being looked at is of a quest of one's own; the
// latest scene loaded is one nobody sent.
constexpr uint32_t kOwnRecord = kRam + 0xB74u;
constexpr uint32_t kOwnScene = kRam + 0xB78u;
// The guest was told that the host's story is behind its own.
constexpr uint32_t kHostBehind = kRam + 0xB7Cu;
// The flags and quests that are not in the object now: the guest's own while
// the setting is off, the host's while it is on. Only the bits of kChests,
// kQuestFlags and every quest but kWorldQuests count.
constexpr uint32_t kOtherFlags = kRam + 0xB80u;
constexpr uint32_t kFlagBytes = (kChests.end + 7) / 8;
constexpr uint32_t kOtherQuests = kOtherFlags + kFlagBytes;
constexpr uint32_t kQuestBytes = kQuestCount / 2;
// The legacy boss's battle being answered for (its number, or kNoBattle), and
// by party index, a bit each: who will answer, who did, who gave its
// experience. What this machine did, the message about to go out, and the
// frames waited, 0 while not waiting.
constexpr uint32_t kLevelBattle = kRam + 0xC50u;
constexpr uint32_t kLevelHello = kRam + 0xC54u;
constexpr uint32_t kLevelDecided = kRam + 0xC58u;
constexpr uint32_t kLevelGave = kRam + 0xC5Cu;
constexpr uint32_t kLevelMine = kRam + 0xC60u;
constexpr uint32_t kLevelSend = kRam + 0xC64u;
constexpr uint32_t kLevelWait = kRam + 0xC68u;
constexpr uint32_t kNoBattle = 0xFFFFFFFFu;
constexpr uint32_t kMineGave = 1, kMineSent = 2;
constexpr uint32_t kSendNothing = 0, kSendHello = 1, kSendAnswer = 2;
constexpr uint32_t kHelloFrames = 300;
// The flag of message 106: kMark, a party index, and the bits.
constexpr uint32_t kMark = 0x80, kMarkGave = 4, kMarkAnswer = 8;
// The host's map record, the latest received, and what 0x020A4110 is about to
// change of the host's map here: its level, and its name.
constexpr uint32_t kHostMap = kRam + 0xC70u;
constexpr uint32_t kMapLevelWas = kRam + 0xC90u;
constexpr uint32_t kMapNameWas = kRam + 0xC94u;
constexpr uint32_t kMapNameSize = 64;
static_assert(kJoined + kSize <= kLastScene);
static_assert(kSectionObject <= kFlagBytes);
static_assert(kOtherQuests + kQuestBytes <= kLevelBattle);
static_assert(kHostMap + dq9::kMapRecord <= kMapLevelWas);
static_assert(kMapNameWas + kMapNameSize <= kRam + 0x1000u);

// The scene task: the chapter and the shared byte of the scene's header, its
// number and maps, whether it is the next part of another, who sent it (-1 for
// nobody), and bit 0 of +376 for one the host sent.
constexpr uint32_t kSceneChapter = 12;
constexpr uint32_t kSceneIsShared = 18;
constexpr uint32_t kSceneId = 22;
constexpr uint32_t kSceneMap = 26;
constexpr uint32_t kSceneMap2 = 28;
constexpr uint32_t kSceneNextPart = 253;
constexpr uint32_t kSceneSender = 278;  // s8
constexpr uint32_t kSceneFromHost = 376;
constexpr uint32_t kLastStoryChapter = 18;  // 19 is the quests after it
constexpr uint32_t kFirstQuestScene = 50000;
// What the game tells a guest alone, at places only the host may use.
constexpr uint16_t kGuestScenes[] = {4052,  11340, 14125, 14905, 14906,
                                     14907, 14908, 14909, 14910};
constexpr uint8_t kTalkRecord = 0;       // triggers on talking to somebody
constexpr uint8_t kSceneEndRecord = 11;  // and after a scene
constexpr uint32_t kFieldRequest = 17580;  // u16, the scene to ask the host for

constexpr uint32_t kSession = 0x020FEFECu;  // 0x0202B7E8

constexpr uint32_t kGame = 0x020F33D8u;  // 0x0200F398
constexpr uint32_t kActors = kGame + 8u;  // pointers, the party's four first
constexpr uint32_t kOwnIndex = kGame + 940u;
constexpr uint16_t kActorAlly = 0x1000;  // of an actor's u16 at +0: no player
constexpr uint32_t kPartySlots = 4;

// The story so far: the number of the summary the menu and the title show.
// Nothing in the game sets 94, Aquila's ambush on the Starflight Express: it
// is set here between the fall and Wormwood Creek (the scene after which the
// game goes from 93 to 95).
constexpr uint32_t kSummary = kGame + 23740u;  // 0x0201082C
constexpr uint32_t kAllFyggsSummary = 93, kAmbushSummary = 94;
constexpr uint32_t kWakingScene = 13310;

// The treasure maps: how many (u8), then a record each.
constexpr uint32_t kMaps = kGame + 25844u;
constexpr uint32_t kMapRecords = kMaps + 2u;
constexpr uint32_t kMostMaps = 99;
// The map in use (0x02011748), its record at +108.
constexpr uint32_t kMapInUse = kGame + 25572u;
constexpr uint32_t kMapInUseLevel = 7, kMapInUseName = 44, kMapInUseRecord = 108;
// A map's record: state and kind, who found and cleared it, its place, the
// boss's drops had, the quality or the boss, its level, the seed or the best
// rounds (u16).
constexpr uint32_t kMapFlags = 0, kMapFinder = 1, kMapClearer = 11;
constexpr uint32_t kMapSpot = 21, kMapDrops = 22, kMapWhat = 23, kMapLevel = 24;
constexpr uint32_t kMapSeed = 26, kMapPlayer = 10;
constexpr uint8_t kMapStates = 7, kMapCleared = 4, kMapGrotto = 8, kMapLegacy = 16;
// The same map unpacked (0x020A3A44).
constexpr uint32_t kFullKind = 1, kFullClearer = 14, kFullDrops = 61;
constexpr uint32_t kFullSeed = 76, kFullQuality = 78;
constexpr uint32_t kFullBoss = 76, kFullLevel = 86, kFullRounds = 88;
constexpr uint8_t kFullGrotto = 1;  // 2 a legacy boss

// A battle: its setup, whose +8 is its number (u16), +0x25 a legacy boss
// beaten, +0x2A who started it (s8), +52 who fights; its state; the experience
// of each player.
constexpr uint32_t kBattleSetup = 0x2A0;
constexpr uint32_t kSetupNumber = 8, kSetupLegacy = 0x25, kSetupOwner = 0x2A;
constexpr uint32_t kSetupParty = 52;
constexpr uint32_t kBattleState = 0xEAC, kBattleExp = 22360;
// The results' copies of who won experience, at the pointer's +280: the party
// index, and at +4 the experience with what was won.
constexpr uint32_t kResults = 0x021FFEFCu;
constexpr uint32_t kResultsFirst = 280, kResultsSize = 2460;
constexpr uint32_t kResultsCount = 0x2788;

// What the party has (0x02010838), and where a save has it, from the start of
// the party's section: the bag and the key items as they are, the equipment's
// eight lists end to end, ids then counts, and the gold on hand.
constexpr uint32_t kBag = 0x020F33D8u + 10756u;
constexpr uint32_t kBagItems = 12, kBagCounts = 316, kBagSlots = 152;
constexpr uint32_t kGear = 468;
constexpr uint32_t kGearItems = 3024, kGearCounts = 3056;  // pointers
constexpr uint16_t kGearSlots[] = {272, 48, 192, 96, 144, 80, 112, 64};
constexpr uint32_t kKeyItems = 3588;
constexpr uint32_t kKeyItemsItems = 12, kKeyItemsCounts = 200, kKeySlots = 94;
constexpr uint32_t kGold = 3948;
constexpr uint32_t kGoldLimit = 9999999;
constexpr uint32_t kPartyBeforeStory = 11432;
constexpr uint32_t kSavedBag = 7516, kSavedGear = 7984, kSavedGearCounts = 10000;
constexpr uint32_t kSavedKeyItems = 11016, kSavedGold = 11312;
constexpr uint8_t kMostOfAnItem = 99;
constexpr uint16_t kFygg = 22169;
// Given by somebody during chapter 14, step 6, and needed by the doors of
// chapter 16.
constexpr uint16_t kUltimateKey = 22044;

struct Object {
    uint8_t b[kSize];

    const uint8_t* Line(uint32_t i) const { return b + i * kLineSize; }
    uint8_t* Line(uint32_t i) { return b + i * kLineSize; }
    bool Flag(uint32_t n) const {
        return (b[kFlags + n / 8] >> (n % 8)) & 1;
    }
    void SetFlag(uint32_t n, bool on) {
        const uint8_t bit = static_cast<uint8_t>(1u << (n % 8));
        uint8_t& byte = b[kFlags + n / 8];
        byte = static_cast<uint8_t>(on ? byte | bit : byte & ~bit);
    }
    uint8_t Quest(uint32_t n) const {
        return (b[kQuests + n / 2] >> (n % 2 * 4)) & 3;
    }
    // With the bits of a quest heard of and downloaded.
    uint8_t QuestBits(uint32_t n) const {
        return (b[kQuests + n / 2] >> (n % 2 * 4)) & 15;
    }
    void SetQuestBits(uint32_t n, uint8_t bits) {
        const uint32_t shift = n % 2 * 4;
        uint8_t& byte = b[kQuests + n / 2];
        byte = static_cast<uint8_t>((byte & ~(15u << shift)) | (bits << shift));
    }
    void SetQuest(uint32_t n, uint8_t state) {
        const uint32_t shift = n % 2 * 4;
        uint8_t& byte = b[kQuests + n / 2];
        byte = static_cast<uint8_t>((byte & ~(3u << shift)) | (state << shift));
    }
};

void Read(uint32_t address, uint8_t* out, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) out[i] = bus_read_u8(address + i);
}

void Write(uint32_t address, const uint8_t* in, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) bus_write_u8(address + i, in[i]);
}

// A story line's place: chapter, step, sub-step.
uint32_t Place(const uint8_t* line) {
    return (line[0] << 16) | (line[1] << 8) | line[2];
}

bool QuestFlag(uint32_t n) {
    for (const Range& range : kQuestFlags)
        if (n >= range.first && n < range.end) return true;
    return false;
}

bool WorldQuest(uint32_t row) {
    for (const uint8_t quest : kWorldQuests)
        if (quest == row) return true;
    return false;
}

// The bits of byte `i` of the flags that are each player's own.
uint8_t OwnFlagMask(uint32_t i) {
    uint8_t mask = 0;
    for (uint32_t n = i * 8; n < i * 8 + 8; ++n)
        if (QuestFlag(n) || (n >= kChests.first && n < kChests.end))
            mask |= static_cast<uint8_t>(1u << (n % 8));
    return mask;
}

// The same of byte `i` of the quests' states.
uint8_t OwnQuestMask(uint32_t i) {
    return static_cast<uint8_t>((WorldQuest(i * 2) ? 0 : 0x0F) |
                                (WorldQuest(i * 2 + 1) ? 0 : 0xF0));
}

uint8_t Mix(uint8_t rest, uint8_t own, uint8_t mask) {
    return static_cast<uint8_t>((rest & ~mask) | (own & mask));
}

// A guest who has its own chests and quests in the object now.
bool HasOwn() {
    return nds_bus_title_ram_contains(kRam) && bus_read_u32(kVisiting) &&
           bus_read_u32(kShared);
}

// The host's changes that 0x0206E568 is about to take: not of what is this
// guest's own.
void KeepOwnFromHost() {
    for (uint32_t i = 0; i < kPendingFlagBytes; ++i) {
        const uint32_t host = kObject + kPendingFlags + i;
        bus_write_u8(host, Mix(bus_read_u8(host),
                               bus_read_u8(kObject + kFlags + i),
                               OwnFlagMask(i)));
    }
    for (uint32_t i = 0; i < kPendingQuestBytes; ++i) {
        const uint32_t host = kObject + kPendingQuests + i;
        const uint32_t byte = kFirstHostQuest / 2 + i;
        bus_write_u8(host, Mix(bus_read_u8(host),
                               bus_read_u8(kObject + kQuests + byte),
                               OwnQuestMask(byte)));
    }
}

// The world's object now, with the host's pending changes as 0x0206E568 takes
// them.
Object Now() {
    Object now;
    Read(kObject, now.b, kSize);
    if (!bus_read_u32(kObject + kPendingA) && !bus_read_u32(kObject + kPendingB))
        return now;
    for (uint32_t i = 0; i < kLines; ++i) {
        uint8_t line[kLineSize];
        Read(kObject + kPendingLines + i * kLineSize, line, kLineSize);
        if (Place(line) >= Place(now.Line(i)))
            std::memcpy(now.Line(i), line, kLineSize);
    }
    if (HasOwn()) KeepOwnFromHost();
    Read(kObject + kPendingFlags, now.b + kFlags, kPendingFlagBytes);
    Read(kObject + kPendingQuests, now.b + kQuests + kFirstHostQuest / 2,
         kPendingQuestBytes);
    return now;
}

// Whether the world was at `own`'s place of a line at some time from `joined`
// to `now`.
bool Reached(const uint8_t* own, const uint8_t* joined, const uint8_t* now) {
    return Place(own) >> 8 >= Place(joined) >> 8 && Place(own) <= Place(now);
}

void MergeLine(uint8_t* own, const uint8_t* joined, const uint8_t* now) {
    // The host alone got its first map: a guest can still ask for one at home.
    const uint8_t had = own[0] == kMapGivenChapter ? own[3] & kMapGiven : 0;
    if (Place(now) > Place(own)) {
        std::memcpy(own, now, kLineSize);
        if (own[0] == kMapGivenChapter)
            own[3] = static_cast<uint8_t>((own[3] & ~kMapGiven) | had);
        return;
    }
    for (const uint32_t set : {0u, 13u}) {
        for (uint32_t i = set + 3; i < set + 7; ++i) {
            const uint8_t changed = joined[i] ^ now[i];
            own[i] = static_cast<uint8_t>((own[i] & ~changed) | (now[i] & changed));
        }
    }
    if (own[0] == kMapGivenChapter)
        own[3] = static_cast<uint8_t>((own[3] & ~kMapGiven) | had);
    for (const uint32_t set : {8u, 20u}) {
        for (uint32_t i = set; i < set + 8; i += 2)
            if (std::memcmp(joined + i, now + i, 2) != 0)
                std::memcpy(own + i, now + i, 2);
    }
}

// The quests that are the host's. A quest's state is kept only when it agrees with the
// guest's own list of accepted quests, which its save writes as it is: one
// accepted with no slot could be neither done nor given up, and one completed
// would leave its slot behind. Whether it was heard of or downloaded stays the
// guest's.
void MergeQuests(Object* own, const Object& joined, const Object& now) {
    for (const uint32_t n : kWorldQuests) {
        const uint8_t state = now.Quest(n), mine = own->Quest(n);
        const bool slot = dq9::HasQuestSlot(n);
        // Accepted at an earlier save of this visit and given up since.
        const bool stale = mine == kAccepted && !slot;
        if (state == joined.Quest(n) && !stale) continue;
        if ((state == kAccepted) != slot) continue;
        if (mine == kCompleted && state < kAccepted) continue;
        own->SetQuest(n, state);
    }
}

// The visit's story into the guest's own. False when it is not at a point the
// visit went through.
bool MergeStory(Object* own, const Object& joined, const Object& now) {
    bool all = true;
    for (uint32_t i = 0; i < kLines; ++i) {
        if (Reached(own->Line(i), joined.Line(i), now.Line(i))) continue;
        all = false;
        // A side line the visit did not touch may differ.
        if (i == 0 || std::memcmp(joined.Line(i), now.Line(i), kLineSize) != 0)
            return false;
    }
    const bool advanced = Place(now.Line(0)) > Place(own->Line(0));
    for (uint32_t i = 0; i < kLines; ++i)
        if (std::memcmp(joined.Line(i), now.Line(i), kLineSize) != 0 ||
            (all && Place(now.Line(i)) > Place(own->Line(i))))
            MergeLine(own->Line(i), joined.Line(i), now.Line(i));
    if (all && advanced) {
        for (const Range& range : kStepFlags)
            for (uint32_t n = range.first; n < range.end; ++n)
                if (now.Flag(n) && !QuestFlag(n)) own->SetFlag(n, true);
    }
    for (const Range& range : kStoryFlags)
        for (uint32_t n = range.first; n < range.end; ++n)
            if (joined.Flag(n) != now.Flag(n) && !QuestFlag(n))
                own->SetFlag(n, now.Flag(n));
    MergeQuests(own, joined, now);
    return true;
}

// A list of items: their ids (from 0x8000 on, nothing), their counts, and how
// many fit.
struct Items {
    uint32_t ids, counts, slots;

    uint32_t Find(uint16_t item) const {
        for (uint32_t i = 0; i < slots; ++i)
            if (bus_read_u16(ids + 2 * i) == item) return i;
        return slots;
    }
    void Add(uint16_t item, uint32_t count) const {
        uint32_t at = Find(item);
        for (uint32_t i = 0; at == slots && i < slots; ++i)
            if (bus_read_u16(ids + 2 * i) >= 0x8000u) {
                bus_write_u16(ids + 2 * i, item);
                bus_write_u8(counts + i, 0);
                at = i;
            }
        if (at == slots) return;
        count += bus_read_u8(counts + at);
        bus_write_u8(counts + at, static_cast<uint8_t>(
            count > kMostOfAnItem ? kMostOfAnItem : count));
    }
    // Takes the item out, the ones after it moving up as in the game.
    void Remove(uint16_t item) const {
        for (uint32_t i = Find(item); i < slots; ++i) {
            const bool last = i + 1 == slots;
            bus_write_u16(ids + 2 * i,
                          last ? 0xFFFF : bus_read_u16(ids + 2 * i + 2));
            bus_write_u8(counts + i, last ? 0 : bus_read_u8(counts + i + 1));
        }
    }
};

// The kind of equipment an id is, in the order of kGearSlots, or -1 for an
// item of the bag.
int GearKind(uint16_t item) {
    if (item >= 22000) return -1;
    if (item >= 21000) return 1;  // shields
    if (item >= 19050) return 0;  // weapons
    if (item >= 18000) return 7;  // accessories
    if (item >= 17090) return 6;  // feet
    if (item >= 16093) return 3;  // legs
    if (item >= 15000) return 5;  // arms
    if (item >= 13000) return 2;  // torso
    return 4;                     // head
}

// What the party has, and the copy of it in the save image whose story is at
// `section`: what is given goes to both.
struct Party {
    uint32_t saved;  // the image's section of the party

    explicit Party(uint32_t section) : saved(section - kPartyBeforeStory) {}

    void Give(uint16_t item, uint32_t count = 1) const {
        const int kind = GearKind(item);
        if (kind < 0) {
            Items{kBag + kBagItems, kBag + kBagCounts, kBagSlots}
                .Add(item, count);
            Items{saved + kSavedBag + kBagItems, saved + kSavedBag + kBagCounts,
                  kBagSlots}
                .Add(item, count);
        } else {
            uint32_t before = 0;
            for (int i = 0; i < kind; ++i) before += kGearSlots[i];
            const uint32_t gear = kBag + kGear;
            const uint32_t slots = kGearSlots[kind];
            const uint32_t ids = bus_read_u32(gear + kGearItems + 4 * kind);
            const uint32_t counts = bus_read_u32(gear + kGearCounts + 4 * kind);
            if (ids >= gear && ids + 2 * slots <= gear + kGearItems &&
                counts >= gear && counts + slots <= gear + kGearItems)
                Items{ids, counts, slots}.Add(item, count);
            Items{saved + kSavedGear + 2 * before,
                  saved + kSavedGearCounts + before, slots}
                .Add(item, count);
        }
        std::fprintf(stderr, "[dq9-story] item %u given\n", item);
    }
    void GiveGold(uint32_t gold) const {
        for (const uint32_t at : {kBag + kGold, saved + kSavedGold}) {
            const uint32_t sum = bus_read_u32(at) + gold;
            bus_write_u32(at, sum > kGoldLimit ? kGoldLimit : sum);
        }
        std::fprintf(stderr, "[dq9-story] %u gold given\n", gold);
    }
    // Makes the party have `count` of a key item.
    void Have(uint16_t item, uint32_t count) const {
        bool changed = false;
        for (const uint32_t base : {kBag + kKeyItems, saved + kSavedKeyItems}) {
            const Items items = {base + kKeyItemsItems, base + kKeyItemsCounts,
                                 kKeySlots};
            const uint32_t at = items.Find(item);
            const uint32_t had =
                at < items.slots ? bus_read_u8(items.counts + at) : 0;
            if (had == count) continue;
            changed = true;
            if (count == 0)
                items.Remove(item);
            else if (at < items.slots)
                bus_write_u8(items.counts + at, static_cast<uint8_t>(count));
            else
                items.Add(item, count);
        }
        if (changed)
            std::fprintf(stderr, "[dq9-story] key item %u: %u\n", item, count);
    }
    // At least one, for what is never taken back.
    void Keep(uint16_t item) const {
        const Items items = {kBag + kKeyItems + kKeyItemsItems,
                             kBag + kKeyItems + kKeyItemsCounts, kKeySlots};
        const Items copy = {saved + kSavedKeyItems + kKeyItemsItems,
                            saved + kSavedKeyItems + kKeyItemsCounts, kKeySlots};
        if (items.Find(item) == items.slots || copy.Find(item) == copy.slots)
            Have(item, 1);
    }
};

constexpr uint32_t At(uint32_t chapter, uint32_t step, uint32_t part = 0) {
    return chapter << 16 | step << 8 | part;
}

// The fyggs a story has: one for each of the seven found, until they are given
// back, all of them once more later, and one at the end.
uint32_t Fyggs(const Object& own) {
    const uint8_t* line = own.Line(0);
    const uint32_t step = Place(line) & ~0xFFu;
    const uint8_t step_flags = line[16];
    if (step < At(13, 3)) {
        uint32_t count = 0;
        for (const uint32_t flag : {4u, 5u, 7u, 8u, 9u, 10u, 17u})
            count += own.Flag(flag);
        return count;
    }
    if (step == At(15, 2)) return (step_flags & 0x18) == 0x08 ? 7 : 0;
    if (step == At(17, 1)) return (line[3] & 1) && !(step_flags & 4) ? 1 : 0;
    return 0;
}

// What the host alone was given or gave away in the story that went from `was`
// to `own`. The items a story needs follow from its place and flags; the
// rewards are given once, as it goes past them.
void KeepStoryItems(uint32_t section, const Object& was, const Object& own) {
    const Party party(section);
    const uint32_t before = Place(was.Line(0)), now = Place(own.Line(0));
    const uint32_t step = now & ~0xFFu;
    const uint8_t step_flags = own.Line(0)[16];
    const auto newly = [&](uint32_t flag) {
        return own.Flag(flag) && !was.Flag(flag);
    };

    party.Have(kFygg, Fyggs(own));
    // The Quarantomb's key, for its door.
    party.Have(22162, step == At(4, 2) && (step_flags & 2) && !own.Flag(98));
    // Bodura grass, the serene necklace, the wyrmlight bow, Drunken Dragon.
    party.Have(22164, now >= At(10, 5, 1) && step == At(10, 5) &&
                          !(step_flags & 1));
    party.Have(22165, step == At(13, 6));
    party.Have(22166, step == At(13, 8) || step == At(13, 9));
    party.Have(22167, now >= At(14, 3, 2) && step == At(14, 3));
    if (now >= At(14, 4)) party.Keep(22168);  // the Gittish seal
    if (now >= At(14, 7)) party.Keep(kUltimateKey);
    // Of the quests after the ending.
    if (now >= At(19, 1)) {
        party.Have(22170, step == At(19, 3) && own.Flag(194) &&
                              own.Quest(175) == kAccepted);
        party.Have(22172, step == At(19, 4) && own.Flag(182) && !own.Flag(172));
    }

    const auto headband = [](const Object& story) {
        const uint8_t* line = story.Line(0);
        return line[0] > 4 || (line[0] == 4 && (line[3] & 1));
    };
    if (headband(own) && !headband(was)) party.Give(12200);
    if (newly(27)) {
        party.Give(13009);
        party.GiveGold(2000);
    }
    if (newly(17)) party.GiveGold(3000);
    if (before < At(14, 4, 3) && now >= At(14, 4, 3))
        for (const uint16_t item : {13162, 12785, 15286, 16256, 17303})
            party.Give(item);
    const auto completed = [&](uint32_t row) {
        return own.Quest(row) == kCompleted && was.Quest(row) != kCompleted;
    };
    if (completed(174)) {
        party.Give(22013);
        party.Give(22014);
    }
    // Whoever talks to end this one gets its reward: here, the host.
    const uint32_t host = bus_read_u8(kObject + kPendingQuests + 192 / 2 -
                                      kFirstHostQuest / 2);
    if (completed(192) && (host & 3) == kCompleted) party.Give(13171);
}

// Whether the world's host shares the story: this machine's setting for the
// host itself. False outside multiplayer.
bool WorldShares() {
    if (!bus_read_u32(kSession)) return false;
    if (!dq9::VisitingAnotherWorld()) return dq9::SharedStorySetting();
    return HasOwn();
}

// A guest that does its own quests in the host's world.
bool OwnQuests() { return dq9::VisitingAnotherWorld() && WorldShares(); }

// A quest's entry in the game's list of them (r9 of 0x02095934 and 0x02095B40),
// which has those of the host's place in the story: whether this guest is
// offered it as a quest of its own, however far its own story is.
bool OfferedAsOwn(uint32_t entry) {
    const uint32_t row = bus_read_u16(entry + 2) & 0x1FFu;
    const bool shares = OwnQuests();
    const bool own = shares && !WorldQuest(row);
    if (shares) bus_write_u32(kOwnRecord, own);
    std::fprintf(stderr,
                 "[dq9-story] quest row %u, state %u, for this guest: %s\n", row,
                 bus_read_u8(kObject + kQuests + row / 2) >> (row % 2 * 4) & 3u,
                 own ? "its own" : shares ? "the host's" : "story not shared");
    return own;
}

// A record of triggers: conditions at +8 and actions at +12, each a type, an
// argument, parameters, and the next one. Whether it is about quests of one's
// own, or a gift each player can get, and none of the host's.
bool OwnRecord(uint32_t record) {
    bool own = false;
    const auto quest = [&](uint32_t row) {
        if (WorldQuest(row)) return false;
        own = true;
        return true;
    };
    const auto gift = [&](uint32_t flag) {
        for (const uint16_t n : kGiftFlags)
            if (n == flag) own = true;
    };
    int left = 64;  // a list is never near this long
    for (uint32_t c = bus_read_u32(record + 8); c && left; --left) {
        const uint32_t type = bus_read_u16(c), arg = bus_read_u16(c + 2);
        switch (type) {
        case 0: case 1:
            gift(arg);
            break;
        case 20: case 21: case 22: case 25: case 28: case 37: case 38: case 51:
            if (!quest(arg)) return false;
            break;
        case 53: case 54: case 55: case 56: case 57: case 58: case 59: case 60:
        case 61:
            if (!quest(bus_read_u16(c + 4))) return false;
            break;
        }
        c = bus_read_u32(c + 12);
    }
    left = 64;
    for (uint32_t a = bus_read_u32(record + 12); a && left; --left) {
        const uint32_t type = bus_read_u16(a), arg = bus_read_u16(a + 2);
        switch (type) {
        case 100:
            gift(arg);
            break;
        case 125: case 126: case 127: case 129: case 130: case 131: case 144:
        case 156: case 157: case 176: case 188: case 190:
            if (!quest(arg)) return false;
            break;
        }
        a = bus_read_u32(a + 20);
    }
    return own;
}

// Whether a condition is on the person talked to, and who.
bool Person(uint32_t condition, uint32_t* who) {
    const uint32_t type = bus_read_u16(condition);
    *who = bus_read_u16(condition + 2);
    return type == 6 || (type >= 53 && type <= 61);
}

// A record with what somebody tells guests alone, when a later one of the same
// type is that person's for a quest of one's own.
bool SendsGuestAway(uint32_t record) {
    bool guests = false, person = false;
    uint32_t who = 0, other = 0;
    int left = 64;
    for (uint32_t c = bus_read_u32(record + 8); c && left; --left) {
        if (bus_read_u16(c) == 23 && bus_read_u16(c + 2) == 3) guests = true;
        if (Person(c, &other)) {
            person = true;
            who = other;
        }
        c = bus_read_u32(c + 12);
    }
    if (!guests || !person || bus_read_u8(record + 6) != kTalkRecord)
        return false;
    left = 4096;
    for (uint32_t r = bus_read_u32(record + 16); r && left;
         r = bus_read_u32(r + 16), --left) {
        int most = 64;
        for (uint32_t c = bus_read_u32(r + 8); c && most; --most) {
            if (Person(c, &other) && other == who) {
                if (OwnRecord(r)) return true;
                break;
            }
            c = bus_read_u32(c + 12);
        }
    }
    return false;
}

using MapRecord = uint8_t[dq9::kMapRecord];

uint16_t Seed(const MapRecord& map) {
    return static_cast<uint16_t>(map[kMapSeed] | map[kMapSeed + 1] << 8);
}

void SetSeed(MapRecord* map, uint32_t value) {
    (*map)[kMapSeed] = static_cast<uint8_t>(value);
    (*map)[kMapSeed + 1] = static_cast<uint8_t>(value >> 8);
}

uint32_t MapCount() {
    const uint32_t count = bus_read_u8(kMaps);
    return count > kMostMaps ? kMostMaps : count;
}

uint32_t MapAt(uint32_t i) { return kMapRecords + i * dq9::kMapRecord; }

// Whether two records are of the same grotto, or of the same legacy boss.
bool SameMap(const MapRecord& a, const MapRecord& b) {
    if ((a[kMapFlags] ^ b[kMapFlags]) & (kMapGrotto | kMapLegacy)) return false;
    if (a[kMapWhat] != b[kMapWhat]) return false;
    return !(a[kMapFlags] & kMapGrotto) ||
           (Seed(a) == Seed(b) && a[kMapSpot] == b[kMapSpot]);
}

// This player's own copy of a map, the highest level of a legacy boss's, or 0.
uint32_t OwnCopy(const MapRecord& map) {
    uint32_t best = 0;
    for (uint32_t i = 0; i < MapCount(); ++i) {
        MapRecord own;
        Read(MapAt(i), own, sizeof(own));
        if (SameMap(own, map) &&
            (!best || own[kMapLevel] > bus_read_u8(best + kMapLevel)))
            best = MapAt(i);
    }
    return best;
}

// The host's map as this guest has just cleared it (`full`, with its name as
// who did). False when the host's record is not of this map.
bool ClearedMap(uint32_t full, bool gave, MapRecord* out) {
    MapRecord& map = *out;
    MapRecord host;
    Read(kHostMap, host, sizeof(host));
    std::memset(map, 0, sizeof(map));
    std::memcpy(map + kMapFinder, host + kMapFinder, kMapPlayer);
    Read(full + kFullClearer, map + kMapClearer, kMapPlayer);
    map[kMapSpot] = host[kMapSpot];
    if (bus_read_u8(full + kFullKind) == kFullGrotto) {
        map[kMapFlags] = kMapCleared | kMapGrotto;
        map[kMapWhat] = bus_read_u8(full + kFullQuality);
        SetSeed(out, bus_read_u16(full + kFullSeed));
    } else {
        map[kMapFlags] = kMapCleared | kMapLegacy;
        map[kMapWhat] = bus_read_u8(full + kFullBoss);
        map[kMapLevel] = bus_read_u8(full + kFullLevel);
        SetSeed(out, bus_read_u16(full + kFullRounds));
        // Of the drops of the level it had, unless it went up.
        for (uint32_t i = 0; gave && i < 3; ++i)
            if (bus_read_u8(full + kFullDrops + i))
                map[kMapDrops] |= static_cast<uint8_t>(1u << i);
    }
    return map[kMapSpot] && SameMap(map, host);
}

void KeepMap(uint32_t full, bool gave) {
    MapRecord map;
    if (!ClearedMap(full, gave, &map)) {
        std::fprintf(stderr, "[dq9-story] the host's map is not known here\n");
        return;
    }
    const char* what = "marked as cleared";
    const uint32_t at = OwnCopy(map);
    if (at) {
        MapRecord own;
        Read(at, own, sizeof(own));
        if ((map[kMapFlags] & kMapLegacy) && own[kMapLevel] != map[kMapLevel]) {
            // One fought at another level is another map, until it goes up.
            if (!gave || own[kMapLevel] > map[kMapLevel]) return;
            own[kMapLevel] = map[kMapLevel];
            own[kMapDrops] = map[kMapDrops];
            SetSeed(&own, 0);
            what = "levelled up";
        } else if (map[kMapFlags] & kMapLegacy) {
            SetSeed(&own, Seed(map));
        }
        own[kMapFlags] = static_cast<uint8_t>((own[kMapFlags] & ~kMapStates) |
                                              kMapCleared);
        std::memcpy(own + kMapClearer, map + kMapClearer, kMapPlayer);
        Write(at, own, sizeof(own));
    } else {
        const uint32_t count = MapCount();
        if (count >= kMostMaps) {
            std::fprintf(stderr, "[dq9-story] no room for the host's map\n");
            return;
        }
        Write(MapAt(count), map, sizeof(map));
        bus_write_u8(kMaps, static_cast<uint8_t>(count + 1));
        what = "added";
    }
    std::fprintf(stderr, "[dq9-story] the host's map %s: %s %u, level %u\n",
                 what, map[kMapFlags] & kMapLegacy ? "legacy boss" : "grotto",
                 map[kMapWhat], map[kMapLevel]);
}

bool Fights(uint32_t setup, uint32_t index) {
    return index < kPartySlots && (bus_read_u8(setup + kSetupParty) >> index & 1);
}

// Whether a battle (0x2A0 its setup) is against a legacy boss everybody here
// answers for.
bool Answering(uint32_t battle) {
    return nds_bus_title_ram_contains(kRam) && WorldShares() &&
           bus_read_u8(bus_read_u32(battle + kBattleSetup) + kSetupLegacy);
}

bool Started(uint32_t battle) {
    return static_cast<int8_t>(bus_read_u8(bus_read_u32(battle + kBattleSetup) +
                                           kSetupOwner)) ==
           static_cast<int32_t>(bus_read_u32(kOwnIndex));
}

// Forgets the last battle's answers when `battle` is another.
void AnswersFor(uint32_t battle) {
    if (bus_read_u32(kLevelBattle) == battle) return;
    bus_write_u32(kLevelBattle, battle);
    for (const uint32_t at : {kLevelHello, kLevelDecided, kLevelGave,
                              kLevelMine, kLevelSend, kLevelWait})
        bus_write_u32(at, 0);
}

void Mark(uint32_t mask, uint32_t index) {
    bus_write_u32(mask, bus_read_u32(mask) | 1u << index);
}

// Whether a player fighting has not answered yet.
bool Unanswered(uint32_t battle) {
    const uint32_t setup = bus_read_u32(battle + kBattleSetup);
    const uint32_t hello = bus_read_u32(kLevelHello);
    const uint32_t decided = bus_read_u32(kLevelDecided);
    const bool late = bus_read_u32(kLevelWait) >= kHelloFrames;
    for (uint32_t i = 0; i < kPartySlots; ++i) {
        if (!Fights(setup, i) || i == bus_read_u32(kOwnIndex) ||
            i == bus_read_u8(setup + kSetupOwner) || (decided >> i & 1))
            continue;
        const uint32_t actor = bus_read_u32(kActors + 4 * i);
        if (!actor || (bus_read_u16(actor) & kActorAlly)) continue;
        if ((hello >> i & 1) || !late) return true;
    }
    return false;
}

// Takes from the battle's experience, and from the results, what a player gave.
void TakeExperience(uint32_t battle, uint32_t index) {
    const uint32_t at = battle + kBattleExp + 4 * index;
    const uint32_t exp = bus_read_u32(at);
    bus_write_u32(at, 0);
    const uint32_t results = bus_read_u32(kResults);
    if (!results || !exp) return;
    const uint32_t count = bus_read_u8(results + kResultsCount);
    for (uint32_t i = 0; i < count && i < kPartySlots; ++i) {
        const uint32_t one = results + kResultsFirst + i * kResultsSize;
        if (bus_read_u8(one) == index)
            bus_write_u32(one + 4, bus_read_u32(one + 4) - exp);
    }
}

bool StoryScene(uint32_t scene) {
    const uint32_t chapter = bus_read_u8(scene + kSceneChapter);
    return chapter >= 1 && chapter <= kLastStoryChapter &&
           bus_read_u16(scene + kSceneId) < kFirstQuestScene;
}

bool GuestScene(uint32_t id) {
    for (const uint16_t scene : kGuestScenes)
        if (scene == id) return true;
    return false;
}

// Whether this guest's world is at a place the host has not reached.
bool AheadOfHost() {
    for (uint32_t i = 0; i < kLines; ++i) {
        uint8_t here[3], host[3];
        Read(kObject + i * kLineSize, here, 3);
        Read(kObject + kPendingLines + i * kLineSize, host, 3);
        if (Place(here) > Place(host)) return true;
    }
    return false;
}

// Whether the field is on screen, neither black nor fading, on both engines. Its
// object starts with the screen fader (0x0203AEF0): engine A at +0x0C, B at
// +0x18, each the brightness (f32), its target (s32) and the frames left (s32).
bool FieldShows() {
    const uint32_t field = dq9::FieldLoaded() ? dq9::FieldObject() : 0;
    if (!field || dq9::FieldCutscene()) return false;
    for (const uint32_t at : {field + 0x0Cu, field + 0x18u})
        if (bus_read_u32(at + 4) != 0 ||
            static_cast<int32_t>(bus_read_u32(at + 8)) > 0)
            return false;
    return true;
}

// Lines wait for the field to have shown for kSettled frames, or kLongest
// frames in all, and then stay for kShowMs.
constexpr int kSettled = 30, kLongest = 900;
constexpr int64_t kShowMs = 20000;
std::vector<const char*> g_to_tell;
int g_shown_frames = 0, g_waited_frames = 0;

// Tells this player, and nobody else, a text of [shared_story].
void Tell(const char* key) { g_to_tell.push_back(key); }

void Say(const char* key) {
    const uint32_t language = dq9::TextLanguage();
    const std::string text = dq9::Tr("shared_story", key, language);
    NdsChatLine line;
    line.source = NdsChatSource::System;
    line.show_ms = kShowMs;
    line.text = language == 6u
                    ? dq9::SjisToUtf8(text)
                    : dq9::DecodeText(
                          reinterpret_cast<const uint8_t*>(text.data()),
                          text.size());
    std::fprintf(stderr, "[dq9-story] told: %s\n", key);
    nds_netplay_chat_push(line);
}

// Every frame: the lines waiting.
void SayWaiting() {
    // Quit to the title in the middle of a visit: nobody is left to tell.
    if (dq9::TitleScreen()) g_to_tell.clear();
    if (g_to_tell.empty()) {
        g_shown_frames = g_waited_frames = 0;
        return;
    }
    g_shown_frames = FieldShows() ? g_shown_frames + 1 : 0;
    if (g_shown_frames < kSettled && ++g_waited_frames < kLongest) return;
    for (const char* key : g_to_tell) Say(key);
    g_to_tell.clear();
}

// Every frame: tells a host that shares the story when a guest has arrived, one
// that has been in the party for kSettled frames.
void WatchGuests() {
    static uint32_t known = 0;
    static int frames = 0;
    uint32_t guests = 0;
    if (bus_read_u32(kSession) && !dq9::VisitingAnotherWorld()) {
        for (uint32_t i = 1; i < kPartySlots; ++i) {
            const uint32_t actor = bus_read_u32(kActors + 4 * i);
            if (actor && !(bus_read_u16(actor) & kActorAlly)) guests |= 1u << i;
        }
    }
    known &= guests;
    if (guests == known) {
        frames = 0;
        return;
    }
    if (++frames < kSettled) return;
    known = guests;
    frames = 0;
    if (dq9::SharedStorySetting()) Tell("guest_joined");
}

// On joining: whether the story will be kept, by the step the guest's own is
// at against the host's then (Reached).
void TellJoined() {
    uint8_t line[3];
    Read(kJoined, line, 3);
    const uint32_t own = bus_read_u32(kOwnPlace) >> 8, host = Place(line) >> 8;
    bus_write_u32(kHostBehind, own > host);
    Tell(own < host ? "joined_behind" : own > host ? "joined_ahead" : "joined");
}

// Tells a guest ahead of the host when the world comes to its own place.
void TellCaughtUp() {
    if (!HasOwn() || !bus_read_u32(kHostBehind)) return;
    uint8_t line[3];
    Read(kObject, line, 3);
    if (Place(line) < bus_read_u32(kOwnPlace)) return;
    bus_write_u32(kHostBehind, 0);
    Tell("caught_up");
}

// The host's setting during a visit, with the chests' and quests' states it
// calls for.
void SetShared(bool shared) {
    if ((bus_read_u32(kShared) != 0) == shared) return;
    bus_write_u32(kShared, shared);
    if (shared) bus_write_u32(kHadOwn, 1);
    const auto swap = [](uint32_t live, uint32_t other, uint8_t mask) {
        const uint8_t now = bus_read_u8(live);
        bus_write_u8(live, Mix(now, bus_read_u8(other), mask));
        bus_write_u8(other, now);
    };
    for (uint32_t i = 0; i < kFlagBytes; ++i)
        swap(kObject + kFlags + i, kOtherFlags + i, OwnFlagMask(i));
    for (uint32_t i = 0; i < kQuestBytes; ++i)
        swap(kObject + kQuests + i, kOtherQuests + i, OwnQuestMask(i));
    std::fprintf(stderr, "[dq9-story] the host shares the story: %s\n",
                 shared ? "yes" : "no");
    if (shared) TellJoined();
}

// Puts aside what is this player's own, before the host's world replaces it.
// True the first time in a session.
bool TakeOwn() {
    if (bus_read_u32(kOwnTaken)) return false;
    uint8_t own[kFlagBytes + kQuestBytes];
    Read(kObject + kFlags, own, kFlagBytes);
    Read(kObject + kQuests, own + kFlagBytes, kQuestBytes);
    Write(kOtherFlags, own, sizeof(own));
    uint8_t line[3];
    Read(kObject, line, 3);
    bus_write_u32(kOwnPlace, Place(line));
    bus_write_u32(kHadOwn, 0);
    bus_write_u32(kVisiting, 0);
    bus_write_u32(kShared, 0);
    bus_write_u32(kOwnRecord, 0);
    bus_write_u32(kOwnTaken, 1);
    return true;
}

// Gives the guest's own story, in the save section at `section`, what it keeps
// of the visit. The text to tell the player after it, or null. With `go_on` the
// visit does, and the next time only what has changed since now counts: a flag
// set before this save and cleared after it is cleared in the guest's own too.
const char* KeepVisit(uint32_t section, const char* when, bool go_on) {
    Object own;
    Read(section + kSectionObject, own.b, kSize);
    const Object now = Now();

    int chests = 0;
    if (nds_bus_title_ram_contains(kRam) && bus_read_u32(kVisiting) &&
        bus_read_u32(kHadOwn)) {
        Object mine = now;
        if (!bus_read_u32(kShared)) {
            Read(kOtherFlags, mine.b + kFlags, kFlagBytes);
            Read(kOtherQuests, mine.b + kQuests, kQuestBytes);
        }
        for (uint32_t n = kChests.first; n < kChests.end; ++n) {
            if (!mine.Flag(n) || own.Flag(n)) continue;
            own.SetFlag(n, true);
            ++chests;
        }
        for (const Range& range : kQuestFlags)
            for (uint32_t n = range.first; n < range.end; ++n)
                own.SetFlag(n, mine.Flag(n));
        for (uint32_t n = 0; n < kQuestCount; ++n)
            if (!WorldQuest(n)) own.SetQuestBits(n, mine.QuestBits(n));
    }

    const char* story = "off";
    const char* tell = nullptr;
    if (HasOwn()) {
        const Object was = own;
        Object joined;
        Read(kJoined, joined.b, kSize);
        const uint32_t before = Place(own.Line(0));
        const bool kept = MergeStory(&own, joined, now);
        // Not the quests: MergeQuests puts some off until their slot agrees.
        if (kept && go_on) Write(kJoined, now.b, kQuests);
        story = kept ? "kept" : "not at the same point";
        std::fprintf(stderr,
                     "[dq9-story] own %06X, world %06X when joining, %06X now, "
                     "own is now %06X\n",
                     before, Place(joined.Line(0)), Place(now.Line(0)),
                     Place(own.Line(0)));
        const uint32_t line = own.b[kCurrentLine];
        if (kept && line < kLines)
            for (uint32_t i = 0; i < 3; ++i)
                bus_write_u32(section + i * 4, own.Line(line)[i]);
        const bool changed = kept && std::memcmp(was.b, own.b, kSize) != 0;
        if (changed) KeepStoryItems(section, was, own);
        tell = !kept ? "left_unchanged" : changed ? "left" : nullptr;
    }
    Write(section + kSectionObject, own.b, kSize);
    std::fprintf(stderr, "[dq9-story] %s: shared story %s, %d new red chests\n",
                 when, story, chests);
    return tell;
}

}  // namespace

bool dq9::SharedStorySetting() {
    return nds_title_setting_value(kSharedStoryId) != 0;
}

void dq9::AskSharedStory() {
    const uint32_t language = dq9::TextLanguage();
    const auto text = [language](const char* key) {
        const std::string line = dq9::Tr("shared_story_beta", key, language);
        return language == 6u ? dq9::SjisToUtf8(line) : line;
    };
    NdsClosePrompt prompt;
    for (const char* key : {"warning", "backup"}) {
        // The Japanese glyphs are taller: no room for empty lines.
        if (!prompt.lines.empty() && language != 6u) prompt.lines.emplace_back();
        prompt.lines.push_back(text(key));
    }
    prompt.confirm = text("turn_on");
    prompt.cancel = text("keep_off");
    nds_close_prompt_ask(prompt, [] {
        nds_title_menu_set("title.shared_story", 1);
    });
}

void dq9::SharedStoryFrame() {
    WatchGuests();
    SayWaiting();
    if (!nds_bus_title_ram_contains(kRam)) return;
    if (bus_read_u32(kLeft)) bus_write_u32(kLeft, 0);
    if (!bus_read_u32(kSession)) {
        if (bus_read_u32(kOwnTaken)) bus_write_u32(kOwnTaken, 0);
        return;
    }
    if (!bus_read_u32(kVisiting) || !dq9::VisitingAnotherWorld()) return;
    const int shared = dq9::HostSharedStory();
    if (shared >= 0) SetShared(shared != 0);
    TellCaughtUp();
    uint8_t map[kMapRecord];
    if (HasOwn() && dq9::HostMap(map)) Write(kHostMap, map, kMapRecord);
}

bool dq9::MapInUse(uint8_t* out) {
    if (!dq9::SharedStorySetting() || !bus_read_u8(kMapInUse)) return false;
    Read(kMapInUse + kMapInUseRecord, out, kMapRecord);
    return true;
}

bool dq9::VisitJoined() {
    return dq9::VisitingAnotherWorld() && nds_bus_title_ram_contains(kRam) &&
           bus_read_u32(kVisiting);
}

bool dq9::VisitShares() { return OwnQuests(); }

bool dq9::SharedStoryLocked() { return bus_read_u32(kSession) != 0; }

// Before `bl 0x02001A40` at 0x021CDD10, a piece of the host's lines and flags
// arriving at a guest.
NDS_TITLE_HOOK void Dq9StoryJoinPiece() {
    if (!nds_bus_map_title_ram(kRam, kRamSize)) return;
    // Joining again in the same session: what is its own is put aside again.
    if (!TakeOwn() && HasOwn()) SetShared(false);
}

// Before `bl 0x02001A40` at 0x021D22CC, a piece of the host's quests arriving
// (r0 = its place in the object, r1 = the bytes, r2 = how many). They can come
// once the guest has its own there.
NDS_TITLE_HOOK void Dq9StoryJoinQuests(uint32_t* r0, uint32_t* r1,
                                       uint32_t* r2) {
    if (!nds_bus_map_title_ram(kRam, kRamSize)) return;
    TakeOwn();
    if (!HasOwn()) return;
    for (uint32_t n = 0; n < *r2; ++n) {
        const uint32_t i = *r0 + n - kObject - kQuests;
        if (i >= kQuestBytes) return;
        const uint8_t host = bus_read_u8(*r1 + n);
        bus_write_u8(kOtherQuests + i, host);
        bus_write_u8(*r1 + n, Mix(host, bus_read_u8(*r0 + n), OwnQuestMask(i)));
    }
}

// Before `mov r8, r0` at 0x0206E56C, the host's changes about to be taken.
NDS_TITLE_HOOK void Dq9StoryTakeChanges() {
    if (HasOwn() && (bus_read_u32(kObject + kPendingA) ||
                     bus_read_u32(kObject + kPendingB)))
        KeepOwnFromHost();
}

// Before `mov r0, r6` at 0x021B0E64: a guest's object is the host's world's.
NDS_TITLE_HOOK void Dq9StoryJoined() {
    if (!nds_bus_map_title_ram(kRam, kRamSize)) return;
    Object now;
    Read(kObject, now.b, kSize);
    Write(kJoined, now.b, kSize);
    bus_write_u32(kShared, 0);
    bus_write_u32(kLastScene, 0);
    bus_write_u32(kSentScene, 0);
    bus_write_u32(kSendAgain, 0);
    bus_write_u32(kOwnRecord, 0);
    bus_write_u32(kOwnScene, 0);
    bus_write_u32(kVisiting, 1);
    if (dq9::HostSharedStory() == 1) SetShared(true);
    std::fprintf(stderr, "[dq9-story] joined a world at %06X\n",
                 Place(now.Line(0)));
}

// Before `bl 0x02075ADC` at 0x020AA6D8, a guest's save writing its part of the
// object (r0 = the part's offset in the save).
NDS_TITLE_HOOK void Dq9StoryGuestSave(uint32_t* r0) {
    const uint32_t image = bus_read_u32(kSaveImage);
    if (!image) return;
    const uint32_t offset = *r0 >= 0x8000u ? *r0 - 0x8000u : *r0;
    KeepVisit(image + offset - kGuestPart - kSectionObject, "guest's save",
              true);
}

// Before `bl 0x020A9A60` at 0x020ABDA4, a guest who left loading its story
// back (r0 = the save's section). When the connection fails while leaving, the
// game does all of it again within the first time (0x0202B204 from 0x021C37A4),
// and then reads the save once more: what the first kept is given again. It
// stays where the visit's copies were, until the next frame.
NDS_TITLE_HOOK void Dq9StoryLeft(uint32_t* r0) {
    const bool ram = nds_bus_title_ram_contains(kRam);
    uint8_t place[kSectionObject];
    Object own;
    if (ram && !bus_read_u32(kVisiting) && bus_read_u32(kLeft)) {
        Read(kOtherFlags, place, kSectionObject);
        Read(kJoined, own.b, kSize);
        Write(*r0, place, kSectionObject);
        Write(*r0 + kSectionObject, own.b, kSize);
        std::fprintf(stderr, "[dq9-story] left again, the same story kept\n");
        return;
    }
    if (const char* tell = KeepVisit(*r0, "left the world", false)) Tell(tell);
    if (!ram) return;
    Read(*r0, place, kSectionObject);
    Read(*r0 + kSectionObject, own.b, kSize);
    Write(kOtherFlags, place, kSectionObject);
    Write(kJoined, own.b, kSize);
    bus_write_u32(kLeft, bus_read_u32(kVisiting));
    bus_write_u32(kVisiting, 0);
    bus_write_u32(kOwnTaken, 0);
}

// Before `ldr r1, [r9, #0x74]` at 0x021BC23C, a scene's header just read (r9 =
// the scene task).
NDS_TITLE_HOOK void Dq9StorySceneLoaded(uint32_t* r9) {
    const uint32_t id = bus_read_u16(*r9 + kSceneId);
    if (id == kWakingScene && !dq9::VisitingAnotherWorld() &&
        bus_read_u32(kSummary) == kAllFyggsSummary) {
        bus_write_u32(kSummary, kAmbushSummary);
        std::fprintf(stderr, "[dq9-story] summary %u\n", kAmbushSummary);
    }
    if (!WorldShares() || !nds_bus_map_title_ram(kRam, kRamSize)) return;
    bus_write_u32(kLastScene, id);
    if (!bus_read_u8(*r9 + kSceneNextPart))
        bus_write_u32(kOwnScene, bus_read_u8(*r9 + kSceneSender) == 0xFF);
    if (!StoryScene(*r9)) return;
    if (dq9::VisitingAnotherWorld() && GuestScene(id)) return;
    if (!bus_read_u8(*r9 + kSceneIsShared))
        std::fprintf(stderr, "[dq9-story] scene %u, shared\n", id);
    bus_write_u8(*r9 + kSceneIsShared, 1);
}

// Before `cmp r0, #0` at 0x021BC600, a shared scene nobody sent starting (r0 =
// this is the host, who tells the others; r9 = the scene task): a guest does
// too, once for a scene of several parts.
NDS_TITLE_HOOK void Dq9StorySceneStarting(uint32_t* r0, uint32_t* r9) {
    if (*r0 || !dq9::VisitingAnotherWorld() || !WorldShares()) return;
    const uint32_t id = bus_read_u16(*r9 + kSceneId);
    if (!StoryScene(*r9) || GuestScene(id) ||
        (bus_read_u8(*r9 + kSceneFromHost) & 1) ||
        bus_read_u8(*r9 + kSceneNextPart))
        return;
    bus_write_u32(kSentScene, id);
    bus_write_u32(kSentMap, bus_read_u16(*r9 + kSceneMap));
    bus_write_u32(kSentMap2, bus_read_u16(*r9 + kSceneMap2));
    bus_write_u32(kSentWait, 0);
    *r0 = 1;
    std::fprintf(stderr, "[dq9-story] scene %u, sent to the others\n", id);
}

// Before `strb r1, [sp, #8]` at 0x021BC74C, that message (r1 = taken from any
// player).
NDS_TITLE_HOOK void Dq9StorySceneMessage(uint32_t* r1) {
    if (dq9::VisitingAnotherWorld()) *r1 = 1;
}

// Before `mov r0, r11` at 0x021CD858, a scene's message arriving for this map
// (r4 = the scene, r9 = the message, r11 = the tasks). From a guest, a busy
// player does not start it at once: the host drops it, to be asked again, and
// a guest asks the host for it later, as the game does for the host's.
NDS_TITLE_HOOK bool Dq9StorySceneArrived(uint32_t* r4, uint32_t* r9,
                                         uint32_t* r11) {
    if (!bus_read_u8(*r9 + 14)) return false;
    if (!WorldShares()) return true;
    if (nds_bus_title_ram_contains(kRam) && bus_read_u32(kLastScene) == *r4)
        return true;
    if (!bus_read_u32(*r11)) {
        std::fprintf(stderr, "[dq9-story] scene %u, from a guest\n", *r4);
        return false;
    }
    if (!dq9::VisitingAnotherWorld()) return true;
    bus_write_u8(*r9 + 14, 0);
    return false;
}

// Before `mov r0, r4` at 0x02194264, each frame of the field (r4 = the tasks,
// r6 = the field): the scene the host has yet to play, asked for again.
NDS_TITLE_HOOK void Dq9StorySceneRetry(uint32_t* r4, uint32_t* r6) {
    if (!dq9::VisitingAnotherWorld() || !WorldShares()) return;
    const uint32_t id = bus_read_u32(kSentScene);
    if (!id || bus_read_u32(*r4) || bus_read_u16(*r6 + kFieldRequest)) return;
    const uint32_t wait = bus_read_u32(kSentWait) + 1;
    bus_write_u32(kSentWait, wait);
    if (wait < kSendAgainFrames) return;
    bus_write_u32(kSentWait, 0);
    if (!AheadOfHost()) {
        bus_write_u32(kSentScene, 0);
        return;
    }
    bus_write_u16(*r6 + kFieldRequest, static_cast<uint16_t>(id));
    bus_write_u32(kSendAgain, 1);
}

// Before `bl 0x021CD6D8` at 0x021942B4, which asks the host for a scene (r0 =
// the message: +0 and +10 the maps, +8 taken from any player, +12 to whom).
NDS_TITLE_HOOK void Dq9StorySceneRequest(uint32_t* r0) {
    if (!dq9::VisitingAnotherWorld() || !nds_bus_title_ram_contains(kRam) ||
        !bus_read_u32(kSendAgain))
        return;
    bus_write_u32(kSendAgain, 0);
    bus_write_u16(*r0, static_cast<uint16_t>(bus_read_u32(kSentMap)));
    bus_write_u16(*r0 + 10, static_cast<uint16_t>(bus_read_u32(kSentMap2)));
    bus_write_u8(*r0 + 8, 1);
    bus_write_u8(*r0 + 12, 0);
}

// Before `cmp r0, #0` at 0x021ADDEC (r0 = a guest is opening a red chest).
NDS_TITLE_HOOK void Dq9ChestAllowGuest(uint32_t* r0) {
    if (*r0 && WorldShares()) *r0 = 0;
}

// Before `bl 0x021CDB00` at 0x021AE564, which marks the red chest just opened
// as opened for everybody. A guest's opening is its own, also for a host whose
// game would take it.
NDS_TITLE_HOOK bool Dq9ChestOwnFlag() { return dq9::VisitingAnotherWorld(); }

// Before `bl 0x0206DF7C` at 0x021CDBD0, that message arriving (r2 = the flag):
// a host never takes a guest's, and a guest with its own chests keeps it with
// the host's.
NDS_TITLE_HOOK bool Dq9ChestOthersFlag(uint32_t* r2) {
    if (!dq9::VisitingAnotherWorld()) return true;
    if (!WorldShares()) return false;
    if (*r2 >= kChests.first && *r2 < kChests.end) {
        const uint32_t at = kOtherFlags + *r2 / 8;
        bus_write_u8(at, static_cast<uint8_t>(bus_read_u8(at) | 1u << (*r2 % 8)));
    }
    return true;
}

// Before `bl 0x02015AA8` at 0x021CFDD8, another player's chest opening (r0 =
// the chest), which stays open for a guest without its own. +22 is 1 while it
// is closed here, +23 is 0 for a red one. With +24 set it closes again after
// the animation and can still be opened, which the game sets for the blue ones
// (0x0201666C).
NDS_TITLE_HOOK void Dq9ChestOthersOpening(uint32_t* r0) {
    if (dq9::VisitingAnotherWorld() && !WorldShares()) return;
    if (bus_read_u8(*r0 + 22) == 1 && bus_read_u8(*r0 + 23) == 0)
        bus_write_u8(*r0 + 24, 1);
}

// Before `ldr r9, [r8, #8]` at 0x020644EC, a record of triggers being looked
// at (r8). At the end of a scene somebody else started, a quest's or a gift's
// is not for this player, nor is the line that sends guests away: true skips it.
NDS_TITLE_HOOK bool Dq9QuestRecord(uint32_t* r8) {
    if (!OwnQuests()) return false;
    const bool own = OwnRecord(*r8);
    bus_write_u32(kOwnRecord, own);
    if (!own) return SendsGuestAway(*r8);
    return bus_read_u8(*r8 + 6) == kSceneEndRecord && !bus_read_u32(kOwnScene);
}

// Before `cmp r1, #3` at 0x02060050, a condition on who this player is (r1 = 2
// for the host or alone, 3 for a guest): a host, for a quest of its own.
NDS_TITLE_HOOK void Dq9QuestAsHost(uint32_t* r1) {
    if ((*r1 != 2 && *r1 != 3) || !OwnQuests() || !bus_read_u32(kOwnRecord))
        return;
    *r1 = *r1 == 2 ? 1 : 0;  // in multiplayer; not in multiplayer
}

// Before `cmp r0, #0` at 0x0206E33C (r0 = a guest, r4 = the quest): the quests
// below 174 are not there for one.
NDS_TITLE_HOOK void Dq9QuestThere(uint32_t* r0, uint32_t* r4) {
    if (*r0 && OwnQuests() && !WorldQuest(*r4)) *r0 = 0;
}

// Before `cmp r0, #0` at 0x020959BC and 0x02095BBC (r0 = the player's index,
// r9 = the quest): a guest is offered only the ones that can be done again.
NDS_TITLE_HOOK void Dq9QuestOffered(uint32_t* r0, uint32_t* r9) {
    if (*r0 && OfferedAsOwn(*r9)) *r0 = 0;
}

// Before `cmp r0, #0` at 0x021A49C8 (r0 = the host or alone), the icon over a
// person who gives quests: a plain one for a guest.
NDS_TITLE_HOOK void Dq9QuestPrompt(uint32_t* r0) {
    if (!*r0 && OwnQuests()) *r0 = 1;
}

// Before `cmp r0, #0` at 0x02096290 (r0 = the player's index, r5 = the quest),
// one accepted: marked when it was as a guest.
NDS_TITLE_HOOK void Dq9QuestAccepted(uint32_t* r0, uint32_t* r5) {
    if (*r0 && OwnQuests() && !WorldQuest(bus_read_u16(*r5 + 2) & 0x1FFu))
        *r0 = 0;
}

// Before `cmp r0, #0` at 0x02062C80 (r0 = a guest, r4 = the action), a quest's
// next step. The game looks for the accepted quest without an end to the
// search, so only one that is there.
NDS_TITLE_HOOK void Dq9QuestStep(uint32_t* r0, uint32_t* r4) {
    const uint32_t row = bus_read_u16(*r4 + 2);
    if (*r0 && OwnQuests() && !WorldQuest(row) && dq9::HasQuestSlot(row))
        *r0 = 0;
}

// Before `cmp r0, #0` at 0x020625B8 (r4 = the action), a quest's mark taken
// away: here alone, not for everybody.
NDS_TITLE_HOOK bool Dq9QuestUnmark(uint32_t* r4) {
    return OwnQuests() && !WorldQuest(bus_read_u16(*r4 + 2));
}

// Before `cmp r0, #0` at 0x021EF5F8, a grotto's boss beaten (r0 = the host or
// alone, r5 = the battle): a guest that fought clears the map too.
NDS_TITLE_HOOK void Dq9MapGrottoCleared(uint32_t* r0, uint32_t* r5) {
    if (*r0 || !OwnQuests()) return;
    if (Fights(bus_read_u32(*r5 + kBattleSetup), bus_read_u32(kOwnIndex)))
        *r0 = 1;
}

// Before `bl 0x020117DC` at 0x021EF658, the cleared map going to the player's
// list (r1 = the map, with this player's name). True skips it: a guest has its
// own copy instead.
NDS_TITLE_HOOK bool Dq9MapKeepGrotto(uint32_t* r1) {
    if (!OwnQuests()) return false;
    KeepMap(*r1, false);
    return true;
}

// Before `cmp r0, #0` at 0x021EE330 (r0 = a legacy boss, r1 = the battle's
// setup), who started the battle having worked out the experience.
NDS_TITLE_HOOK void Dq9LevelBattleWon(uint32_t* r0, uint32_t* r1) {
    if (!*r0 || !WorldShares() || !nds_bus_map_title_ram(kRam, kRamSize)) return;
    bus_write_u32(kLevelBattle, kNoBattle);
    AnswersFor(bus_read_u16(*r1 + kSetupNumber));
}

// Before `cmp r0, #0` at 0x021EE4E8 (r0 = the last of what the one who started
// the battle sends is here, r7 = the battle). True goes to the code that sends
// message 106 (r1 = the setup), to say that this player will answer.
NDS_TITLE_HOOK bool Dq9LevelHello(uint32_t* r0, uint32_t* r1, uint32_t* r7) {
    if (!*r0 || !nds_bus_map_title_ram(kRam, kRamSize) || !Answering(*r7))
        return false;
    const uint32_t setup = bus_read_u32(*r7 + kBattleSetup);
    if (!Fights(setup, bus_read_u32(kOwnIndex))) return false;
    AnswersFor(bus_read_u16(setup + kSetupNumber));
    bus_write_u32(kLevelMine, 0);
    bus_write_u32(kLevelSend, kSendHello);
    *r1 = setup;
    return true;
}

// Before `bl 0x021CD590` at 0x021EE34C and 0x021F022C, message 106 (r2 = its
// flag).
NDS_TITLE_HOOK void Dq9LevelMessage(uint32_t* r2) {
    if (!nds_bus_title_ram_contains(kRam)) return;
    const uint32_t send = bus_read_u32(kLevelSend);
    if (send == kSendNothing) return;
    *r2 = kMark | (bus_read_u32(kOwnIndex) & 3);
    if (send == kSendAnswer) *r2 |= kMarkAnswer;
    if (bus_read_u32(kLevelMine) & kMineGave) *r2 |= kMarkGave;
}

// After it, at 0x021EE350 and 0x021F0230. True goes back to where it was sent
// from.
NDS_TITLE_HOOK bool Dq9LevelMessageSent() {
    if (!nds_bus_title_ram_contains(kRam) || !bus_read_u32(kLevelSend))
        return false;
    bus_write_u32(kLevelSend, kSendNothing);
    return true;
}

// Before `mov r0, r5` at 0x021CD638, message 106 arriving for this battle (r4 =
// its body). True drops it: an answer is not the experience.
NDS_TITLE_HOOK bool Dq9LevelMessageArrived(uint32_t* r4) {
    const uint32_t flag = bus_read_u8(*r4 + 14);
    if (!(flag & kMark)) return false;
    if (!nds_bus_map_title_ram(kRam, kRamSize)) return true;
    const uint32_t index = flag & 3;
    AnswersFor(bus_read_u16(*r4));
    Mark(kLevelHello, index);
    if (!(flag & kMarkAnswer)) return true;
    Mark(kLevelDecided, index);
    if (flag & kMarkGave) Mark(kLevelGave, index);
    std::fprintf(stderr, "[dq9-story] player %u %s the boss its experience\n",
                 index, flag & kMarkGave ? "gave" : "did not give");
    return true;
}

// Before `cmp r1, r0` at 0x021EF76C (r1 = who started the battle, r0 = this
// player, r10 = the battle): whoever fought is asked.
NDS_TITLE_HOOK void Dq9LevelAsk(uint32_t* r0, uint32_t* r1, uint32_t* r10) {
    if (Answering(*r10) &&
        Fights(bus_read_u32(*r10 + kBattleSetup), bus_read_u32(kOwnIndex)))
        *r1 = *r0;
}

// Before `mov r0, r10` at 0x021EF774 (r7 = the map, r10 = the battle). The best
// rounds are a guest's own. True leaves out the question (r0 = the next step,
// 8 being the answer no) for one with nothing to give or to gain.
NDS_TITLE_HOOK bool Dq9LevelFirst(uint32_t* r0, uint32_t* r7, uint32_t* r10) {
    if (!dq9::VisitingAnotherWorld() || !Answering(*r10)) return false;
    MapRecord map = {};
    map[kMapFlags] = kMapLegacy;
    map[kMapWhat] = bus_read_u8(*r7 + kFullBoss);
    const uint32_t level = bus_read_u8(*r7 + kFullLevel);
    const uint32_t own = OwnCopy(map);
    const uint32_t own_level = own ? bus_read_u8(own + kMapLevel) : 0;
    bus_write_u16(*r7 + kFullRounds,
                  own && own_level == level ? bus_read_u16(own + kMapSeed) : 0);
    const uint32_t exp =
        bus_read_u32(*r10 + kBattleExp + 4 * bus_read_u32(kOwnIndex));
    if (exp && own_level <= level) return false;
    *r0 = 8;
    return true;
}

// Before `bl 0x020465D0` at 0x021EFDBC, the question's number (r2 = all the
// battle's experience, unknown to who did not start it; r10 = the battle).
NDS_TITLE_HOOK void Dq9LevelAskHowMuch(uint32_t* r2, uint32_t* r10) {
    if (!Started(*r10) && Answering(*r10))
        *r2 = bus_read_u32(*r10 + kBattleExp + 4 * bus_read_u32(kOwnIndex));
}

// Before `bl 0x020A4110` at 0x021EFF08 and 0x021EFF6C, the answer (r1 = yes,
// r10 = the battle).
NDS_TITLE_HOOK void Dq9LevelAnswer(uint32_t* r1, uint32_t* r10) {
    if (!Answering(*r10)) return;
    if (*r1) {
        bus_write_u32(kLevelMine, bus_read_u32(kLevelMine) | kMineGave);
        // Alone or hosting, who started the battle has the game do it.
        if (!Started(*r10) || dq9::VisitingAnotherWorld())
            Mark(kLevelGave, bus_read_u32(kOwnIndex) & 3);
    }
    bus_write_u8(kMapLevelWas, bus_read_u8(kMapInUse + kMapInUseLevel));
    uint8_t name[kMapNameSize];
    Read(kMapInUse + kMapInUseName, name, sizeof(name));
    Write(kMapNameWas, name, sizeof(name));
}

// Before `bl 0x020117DC` at 0x021EFF14 and 0x021EFF78, the map going to the
// player's list (r1 = the map, r10 = the battle). True skips it: a guest's
// level is of its own copy, and the host's map stays what it is.
NDS_TITLE_HOOK bool Dq9MapKeepLegacy(uint32_t* r1, uint32_t* r10) {
    if (!dq9::VisitingAnotherWorld() || !Answering(*r10)) return false;
    KeepMap(*r1, bus_read_u32(kLevelMine) & kMineGave);
    bus_write_u8(kMapInUse + kMapInUseLevel, bus_read_u8(kMapLevelWas));
    uint8_t name[kMapNameSize];
    Read(kMapNameWas, name, sizeof(name));
    Write(kMapInUse + kMapInUseName, name, sizeof(name));
    return true;
}

// Before `add r0, sp, #8` at 0x021F014C, who started the battle about to send
// everybody's experience (r8 = the battle). True skips it: sent already, the
// others' answers are awaited.
NDS_TITLE_HOOK bool Dq9LevelSendOnce(uint32_t* r8) {
    if (!Answering(*r8)) return false;
    if (bus_read_u32(kLevelWait)) return true;
    // A guest's goes out as none.
    const uint32_t own = bus_read_u32(kOwnIndex) & 3;
    if (bus_read_u32(kLevelGave) >> own & 1) TakeExperience(*r8, own);
    return false;
}

// Before `cmp r0, #0` at 0x021F0160 (r0 = the experience was given, r8 = the
// battle), which takes it from player 0 and its allies: the host's.
NDS_TITLE_HOOK void Dq9LevelHostGave(uint32_t* r0, uint32_t* r8) {
    if (dq9::VisitingAnotherWorld() && Answering(*r8)) *r0 = 0;
}

// Before `add r0, r8, #0x5000` at 0x021F02D0, everybody's experience being here
// (r8 = the battle). True goes to the code that sends message 106, for this
// player's answer.
NDS_TITLE_HOOK bool Dq9LevelSendAnswer(uint32_t* r8) {
    if (!Answering(*r8) || Started(*r8)) return false;
    const uint32_t mine = bus_read_u32(kLevelMine);
    if ((mine & kMineSent) ||
        !Fights(bus_read_u32(*r8 + kBattleSetup), bus_read_u32(kOwnIndex)))
        return false;
    bus_write_u32(kLevelMine, mine | kMineSent);
    bus_write_u32(kLevelSend, kSendAnswer);
    return true;
}

// Before `ldrb r0, [r0, #0x76C]` at 0x021F02D4 (r8 = the battle). True comes
// back here the next frame (r0 = the battle's state), until all have answered.
NDS_TITLE_HOOK bool Dq9LevelWait(uint32_t* r0, uint32_t* r8) {
    if (!Answering(*r8)) return false;
    if (Unanswered(*r8)) {
        bus_write_u32(kLevelWait, bus_read_u32(kLevelWait) + 1);
        *r0 = bus_read_u32(*r8 + kBattleState);
        return true;
    }
    const uint32_t gave = bus_read_u32(kLevelGave);
    for (uint32_t i = 0; i < kPartySlots; ++i) {
        const uint32_t actor = bus_read_u32(kActors + 4 * i);
        const bool ally = actor && (bus_read_u16(actor) & kActorAlly);
        if ((gave >> i & 1) || (ally && (gave & 1))) TakeExperience(*r8, i);
    }
    AnswersFor(kNoBattle);
    return false;
}
