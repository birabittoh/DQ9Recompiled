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
// Red chests (flags 530..829) were the host's alone: guests got its flags, and
// a message when they tried one. Every player now has their own, setting or
// not, as with the blue ones: a guest keeps its flags on joining, opens the
// chests, and has them saved; nobody's opening counts for the others.
#include "shared_story.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "battle_multipliers.h"
#include "io.h"
#include "quest_limit.h"
#include "title_hooks.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kSharedStory = {
    "shared_story",
    "Shared story",
    "When hosting, guests at the same point of the story as you keep the "
    "progress made together in their own save.",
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

// Title RAM, between inn_guests.cpp's slots and headers (mapped with the same
// base and size): guest state, so that savestates carry it.
constexpr uint32_t kRam = 0x08000000u;
constexpr uint32_t kRamSize = 0x400000u;
constexpr uint32_t kVisiting = kRam + 0x800u;  // the copy below is valid
constexpr uint32_t kShared = kRam + 0x804u;    // the host's latest setting
constexpr uint32_t kJoined = kRam + 0x810u;    // the object when joining
static_assert(kJoined + kSize <= kRam + 0x1000u);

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
    if (Place(now) > Place(own)) {
        std::memcpy(own, now, kLineSize);
        return;
    }
    for (const uint32_t set : {0u, 13u}) {
        for (uint32_t i = set + 3; i < set + 7; ++i) {
            const uint8_t changed = joined[i] ^ now[i];
            own[i] = static_cast<uint8_t>((own[i] & ~changed) | (now[i] & changed));
        }
    }
    for (const uint32_t set : {8u, 20u}) {
        for (uint32_t i = set; i < set + 8; i += 2)
            if (std::memcmp(joined + i, now + i, 2) != 0)
                std::memcpy(own + i, now + i, 2);
    }
}

// The host's quests. A quest's state is kept only when it agrees with the
// guest's own list of accepted quests, which its save writes as it is: one
// accepted with no slot could be neither done nor given up, and one completed
// would leave its slot behind. Whether it was heard of or downloaded stays the
// guest's.
void MergeQuests(Object* own, const Object& joined, const Object& now) {
    for (uint32_t n = kFirstHostQuest; n < kQuestCount; ++n) {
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
                if (now.Flag(n)) own->SetFlag(n, true);
    }
    for (const Range& range : kStoryFlags)
        for (uint32_t n = range.first; n < range.end; ++n)
            if (joined.Flag(n) != now.Flag(n)) own->SetFlag(n, now.Flag(n));
    MergeQuests(own, joined, now);
    return true;
}

// Gives the guest's own story, in the save section at `section`, what it keeps
// of the visit.
void KeepVisit(uint32_t section, const char* when) {
    Object own;
    Read(section + kSectionObject, own.b, kSize);
    const Object now = Now();

    int chests = 0;
    for (uint32_t n = kChests.first; n < kChests.end; ++n) {
        if (!now.Flag(n) || own.Flag(n)) continue;
        own.SetFlag(n, true);
        ++chests;
    }

    const char* story = "off";
    if (nds_bus_title_ram_contains(kRam) && bus_read_u32(kVisiting) &&
        bus_read_u32(kShared)) {
        Object joined;
        Read(kJoined, joined.b, kSize);
        const uint32_t before = Place(own.Line(0));
        const bool kept = MergeStory(&own, joined, now);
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
    }
    Write(section + kSectionObject, own.b, kSize);
    std::fprintf(stderr, "[dq9-story] %s: shared story %s, %d new red chests\n",
                 when, story, chests);
}

}  // namespace

bool dq9::SharedStorySetting() {
    return nds_title_setting_value(kSharedStoryId) != 0;
}

void dq9::SharedStoryFrame() {
    if (!nds_bus_title_ram_contains(kRam) || !bus_read_u32(kVisiting) ||
        !dq9::VisitingAnotherWorld())
        return;
    const int shared = dq9::HostSharedStory();
    if (shared < 0 || bus_read_u32(kShared) == static_cast<uint32_t>(shared))
        return;
    bus_write_u32(kShared, static_cast<uint32_t>(shared));
    std::fprintf(stderr, "[dq9-story] the host shares the story: %s\n",
                 shared ? "yes" : "no");
}

// Before `bl 0x02001A40` at 0x021CDD10, a piece of the host's object arriving
// at a guest (r0 = its place in the object, r1 = the piece, r2 = its size):
// the red chests' flags in it become this player's own.
NDS_TITLE_HOOK void Dq9StoryJoinPiece(uint32_t* r0, uint32_t* r1, uint32_t* r2) {
    for (uint32_t i = 0; i < *r2; ++i) {
        const uint32_t offset = *r0 + i - kObject;
        if (offset < kFlags || offset >= kQuests) continue;
        const uint32_t first = (offset - kFlags) * 8;
        uint8_t mask = 0;
        for (uint32_t bit = 0; bit < 8; ++bit)
            if (first + bit >= kChests.first && first + bit < kChests.end)
                mask |= static_cast<uint8_t>(1u << bit);
        if (!mask) continue;
        const uint8_t own = bus_read_u8(*r0 + i), host = bus_read_u8(*r1 + i);
        bus_write_u8(*r1 + i,
                     static_cast<uint8_t>((host & ~mask) | (own & mask)));
    }
}

// Before `mov r0, r6` at 0x021B0E64: a guest's object is the host's world's.
NDS_TITLE_HOOK void Dq9StoryJoined() {
    if (!nds_bus_map_title_ram(kRam, kRamSize)) return;
    Object now;
    Read(kObject, now.b, kSize);
    Write(kJoined, now.b, kSize);
    bus_write_u32(kShared, 0);
    bus_write_u32(kVisiting, 1);
    std::fprintf(stderr, "[dq9-story] joined a world at %06X\n",
                 Place(now.Line(0)));
}

// Before `bl 0x02075ADC` at 0x020AA6D8, a guest's save writing its part of the
// object (r0 = the part's offset in the save).
NDS_TITLE_HOOK void Dq9StoryGuestSave(uint32_t* r0) {
    const uint32_t image = bus_read_u32(kSaveImage);
    if (!image) return;
    const uint32_t offset = *r0 >= 0x8000u ? *r0 - 0x8000u : *r0;
    KeepVisit(image + offset - kGuestPart - kSectionObject, "guest's save");
}

// Before `bl 0x020A9A60` at 0x020ABDA4, a guest who left loading its story
// back (r0 = the save's section).
NDS_TITLE_HOOK void Dq9StoryLeft(uint32_t* r0) {
    KeepVisit(*r0, "left the world");
    if (nds_bus_title_ram_contains(kRam)) bus_write_u32(kVisiting, 0);
}

// Before `cmp r0, #0` at 0x021ADDEC (r0 = a guest is opening a red chest).
NDS_TITLE_HOOK void Dq9ChestAllowGuest(uint32_t* r0) { *r0 = 0; }

// Before `bl 0x021CDB00` at 0x021AE564, which marks the red chest just opened
// as opened for everybody. A guest's opening is its own, also for a host whose
// game would take it.
NDS_TITLE_HOOK bool Dq9ChestOwnFlag() { return dq9::VisitingAnotherWorld(); }

// Before `bl 0x0206DF7C` at 0x021CDBD0, that message arriving: not taken.
NDS_TITLE_HOOK bool Dq9ChestOthersFlag() { return true; }

// Before `bl 0x02015AA8` at 0x021CFDD8, another player's chest opening (r0 =
// the chest). +22 is 1 while it is closed here, +23 is 0 for a red one. With
// +24 set it closes again after the animation and can still be opened, which
// the game sets for the blue ones (0x0201666C).
NDS_TITLE_HOOK void Dq9ChestOthersOpening(uint32_t* r0) {
    if (bus_read_u8(*r0 + 22) == 1 && bus_read_u8(*r0 + 23) == 0)
        bus_write_u8(*r0 + 24, 1);
}
