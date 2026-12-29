// Allow re-spec (Options > Quality of life, [title] respec in settings.toml,
// off by default): on the Allocate Skill Points screen, left takes back points
// already spent, down to 0 in each of the vocation's skill lines. Confirming
// also takes back what those points gave: the line's skills above the new
// total, and the hero's accolades for them. See config/hooks/dq9_arm9_ov013.toml,
// dq9_arm9_ov002.toml and dq9_arm9.toml.
//
// The screen keeps, for each of its five lines, the points spent before it
// opened and the ones added since. Here the latter go below zero; the game's
// own sums (the points left, the total written on Confirm) work as they are.
//
// The scroll's skill (the line's entry that asks for 0 points) goes with the
// scroll, not with the points: it stays.
//
// In multiplayer the other machines keep a copy of the character. They are sent
// its points as always, and take the skills away by themselves where the points
// went down, whatever their own setting: see config/hooks/dq9_arm9_ov017.toml.
// An older build only takes the points.
#include <cstdint>

#include "title_hooks.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kRespec = {
    "respec",
    "Allow re-spec",
    "Left takes back spent skill points, with the skills and accolades they gave.",
    0, 1, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    0,
};

const int kRespecId = nds_title_setting_register(&kRespec);

// The screen (overlay 13).
constexpr uint32_t kLines = 5u;
constexpr uint32_t kSpent = 0x674u;    // s32[5], the points spent before
constexpr uint32_t kAdded = 0x688u;    // s32[5], the points added since
constexpr uint32_t kLineIds = 0x6A9u;  // u8[5], the skill lines
constexpr uint32_t kFullLine = 100u;

// The character's record (character + 336).
constexpr uint32_t kRecord = 336u;
constexpr uint32_t kPoints = 1124u;  // u8 per skill line
constexpr uint32_t kSkills = 2284u;  // a bit per skilltable entry

constexpr uint32_t kCtx = 0x020F33D8u;
constexpr uint32_t kCharacters = kCtx + 8u;  // by id
constexpr uint32_t kOwnId = kCtx + 940u;
constexpr uint32_t kAccolades = kCtx + 0x7504u;      // one bit per number
constexpr uint32_t kAccoladeCount = kAccolades + 0x4Cu;  // u32, bits 0-8
constexpr uint32_t kAccoladeCountMask = 0x1FFu;
constexpr uint32_t kCardTitleWord = kCtx + 0x569Cu + 4u;  // the profile card
constexpr unsigned kCardTitle = 19u;
constexpr uint32_t kCardTitleMask = 0x7FFu;
constexpr uint32_t kFirstTitle = 706u;  // a new game's

// Each line's ten entries of prm/skilltable.bin that points give: their numbers
// and the points they ask for. The same in every version of the game, and only
// in memory on the machine that shows the screen. The hero's accolades for them
// (scenario/title_skl.stb, which tests the hero's points only) are ten numbers
// in the same order, from the first one.
constexpr uint32_t kLineSkills = 10u;
struct SkillLine {
    uint16_t accolade;
    uint16_t skill[kLineSkills];
    uint8_t asks[kLineSkills];
};
constexpr SkillLine kSkillLines[] = {  // from line 1
    {121, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {131, {12, 11, 14, 16, 13, 15, 18, 17, 19, 20},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {141, {22, 23, 24, 27, 26, 25, 28, 29, 30, 31},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {171, {55, 56, 57, 58, 59, 60, 61, 62, 63, 64},
     {3, 7, 13, 21, 31, 44, 57, 70, 84, 100}},
    {201, {88, 90, 89, 94, 91, 92, 93, 95, 96, 97},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {181, {66, 67, 70, 69, 68, 71, 72, 73, 74, 75},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {221, {110, 111, 112, 113, 114, 115, 116, 117, 118, 119},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {231, {122, 121, 124, 125, 126, 123, 128, 127, 129, 130},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {281, {178, 177, 180, 181, 176, 179, 182, 183, 184, 185},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {291, {188, 187, 190, 189, 192, 191, 194, 193, 195, 196},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {341, {242, 244, 243, 246, 245, 248, 249, 247, 250, 251},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {311, {210, 209, 212, 213, 214, 211, 216, 215, 217, 218},
     {3, 7, 13, 22, 35, 42, 58, 76, 88, 100}},
    {151, {33, 34, 35, 36, 37, 39, 38, 43, 41, 42},
     {6, 12, 18, 25, 32, 40, 52, 66, 82, 100}},
    {241, {133, 132, 135, 134, 137, 136, 139, 138, 140, 141},
     {3, 7, 12, 18, 25, 30, 42, 60, 77, 100}},
    {161, {44, 45, 46, 47, 48, 49, 50, 51, 52, 53},
     {8, 16, 28, 40, 48, 56, 70, 80, 90, 100}},
    {191, {77, 78, 79, 80, 81, 82, 83, 84, 85, 86},
     {8, 16, 28, 40, 48, 56, 70, 80, 90, 100}},
    {211, {102, 99, 100, 101, 104, 103, 106, 107, 105, 108},
     {8, 18, 26, 38, 46, 54, 68, 78, 88, 100}},
    {251, {143, 144, 145, 146, 147, 148, 149, 150, 151, 152},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {261, {154, 155, 156, 157, 158, 159, 160, 161, 162, 163},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {271, {165, 166, 167, 168, 169, 170, 171, 172, 173, 174},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {301, {198, 199, 200, 201, 202, 205, 204, 203, 206, 207},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {321, {220, 221, 222, 223, 224, 225, 226, 227, 228, 229},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {331, {231, 232, 233, 234, 235, 236, 237, 238, 239, 240},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {351, {253, 254, 255, 256, 257, 258, 259, 260, 261, 262},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {361, {264, 265, 266, 267, 268, 269, 270, 271, 272, 273},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
    {371, {277, 276, 275, 278, 279, 280, 281, 282, 283, 284},
     {4, 10, 16, 22, 32, 42, 55, 68, 82, 100}},
};
constexpr uint32_t kLastLine = sizeof(kSkillLines) / sizeof(kSkillLines[0]);

bool g_cancel = false;        // B, not left, takes the point back
uint32_t g_lowered = 0;       // the lines Confirm lowered, a bit each
bool g_lost_skills = false;   // until the points are next written

bool Enabled() {
    return nds_title_setting_value(kRespecId) != 0;
}

void LoseAccolade(uint32_t number) {
    const uint32_t at = kAccolades + number / 8u;
    const uint8_t bit = static_cast<uint8_t>(1u << (number % 8u));
    const uint8_t byte = bus_read_u8(at);
    if (!(byte & bit)) return;
    bus_write_u8(at, static_cast<uint8_t>(byte & ~bit));
    const uint32_t count = bus_read_u32(kAccoladeCount);
    if (count & kAccoladeCountMask) bus_write_u32(kAccoladeCount, count - 1u);
    const uint32_t card = bus_read_u32(kCardTitleWord);
    if (((card >> kCardTitle) & kCardTitleMask) == number)
        bus_write_u32(kCardTitleWord,
                      (card & ~(kCardTitleMask << kCardTitle)) |
                          kFirstTitle << kCardTitle);
}

// Takes the skills of a line that ask for more than `points` from a character's
// record, with the hero's accolades.
void LoseSkills(uint32_t record, uint32_t line, uint32_t points, bool hero) {
    if (line == 0 || line > kLastLine) return;
    const SkillLine& skills = kSkillLines[line - 1u];
    for (uint32_t i = 0; i < kLineSkills; ++i) {
        if (skills.asks[i] <= points) continue;
        const uint32_t at = record + kSkills + skills.skill[i] / 8u;
        bus_write_u8(at, static_cast<uint8_t>(bus_read_u8(at) &
                                              ~(1u << (skills.skill[i] % 8u))));
        if (hero) LoseAccolade(skills.accolade + i);
    }
}

}  // namespace

// At 0x02186298 and 0x021862AC: r0 = left, then B, is pressed (or repeats).
// The arrow under the pen comes after both.
NDS_TITLE_HOOK void Dq9RespecLeft(uint32_t* /*pressed*/) { g_cancel = false; }
NDS_TITLE_HOOK void Dq9RespecCancel(uint32_t* pressed) {
    g_cancel = *pressed != 0;
}

// Before `cmp r0, #0` at 0x02186308: r0 = the points added to the line under
// the cursor, one less than they were, already stored; r1 = the screen + 4 *
// the line. Below 0, the game stores r2 (0) in their place, with no sound.
// Left goes on down to minus the points spent. B undoes: the points taken
// back too, one at a time, before it asks to leave the screen.
NDS_TITLE_HOOK void Dq9RespecTake(uint32_t* added, uint32_t* line,
                                  uint32_t* floor) {
    const int32_t now = static_cast<int32_t>(*added);
    if (now >= 0 || !Enabled()) return;
    if (g_cancel) {
        if (now == -1) return;  // it was 0
        bus_write_u32(*line + kAdded, static_cast<uint32_t>(now + 2));
        *added = 0;
        return;
    }
    const int32_t spent = static_cast<int32_t>(bus_read_u32(*line + kSpent));
    if (now + spent >= 0)
        *added = 0;
    else
        *floor = static_cast<uint32_t>(-spent);
}

// Before `cmp r1, #100` at 0x02186344: r1 = the points spent on the line
// before, r0 = the screen + 4 * the line. A line that was full takes no
// points; one with points taken back does (r1 is only added to them next, and
// compared to 100).
NDS_TITLE_HOOK void Dq9RespecGive(uint32_t* line, uint32_t* spent) {
    if (*spent == kFullLine &&
        static_cast<int32_t>(bus_read_u32(*line + kAdded)) < 0)
        *spent = kFullLine - 1u;
}

// 0x0218564C and 0x021856B0: r0 = the text of a line with points added, r8 =
// the points. It has a plus before the number: a space for points taken back,
// which come with their minus.
NDS_TITLE_HOOK void Dq9RespecSign(uint32_t* text, uint32_t* added) {
    constexpr uint32_t kLongest = 200u;
    const bool minus = static_cast<int32_t>(*added) < 0;
    for (uint32_t at = *text + 1u; at < *text + kLongest; ++at) {
        const uint8_t c = bus_read_u8(at);
        if (c == 0) return;
        if ((c != '+' && c != ' ') || bus_read_u8(at - 1u) != '>' ||
            bus_read_u8(at + 1u) != '<')
            continue;
        const uint8_t sign = minus ? ' ' : '+';
        if (c != sign) bus_write_u8(at, sign);
        return;
    }
}

// 0x02184CA4, the points are written to the character (r4 = the screen).
NDS_TITLE_HOOK void Dq9RespecConfirm(uint32_t* screen) {
    g_lowered = 0;
    for (uint32_t i = 0; i < kLines; ++i)
        if (static_cast<int32_t>(bus_read_u32(*screen + kAdded + 4u * i)) < 0)
            g_lowered |= 1u << bus_read_u8(*screen + kLineIds + i);
}

// 0x0209A688 entry, right after: the game gives the character (r1) the skills
// its points have reached.
NDS_TITLE_HOOK void Dq9RespecSkills(uint32_t* character) {
    const uint32_t lowered = g_lowered;
    g_lowered = 0;
    g_lost_skills = lowered != 0;
    if (!lowered) return;
    const uint32_t record = bus_read_u32(*character + kRecord);
    const bool hero =
        bus_read_u32(kCharacters + 4u * bus_read_u32(kOwnId)) == *character;
    for (uint32_t line = 1; line <= kLastLine; ++line)
        if (lowered >> line & 1u)
            LoseSkills(record, line, bus_read_u8(record + kPoints + line), hero);
}

// 0x02168498, the camp menu's screen closes: r0 = how many skills were
// learned. With none it leaves the character's stats as they were; true goes
// on to work them out again (the battle's always does).
NDS_TITLE_HOOK bool Dq9RespecStats(uint32_t* learned) {
    const bool lost = g_lost_skills;
    g_lost_skills = false;
    return lost && *learned == 0;
}

// Multiplayer, sending. The others work the character's stats out again when
// skills arrive, or with a flag of the message with its HP and MP. The points
// must be there first.
//
// The camp menu sends HP and MP, points, then the skills learned, seven to a
// message (0x021CD19C, before `cmp r7, r9`: r9 = how many, r8 = the messages
// sent): with none learned but some lost, true sends one with none in it.
NDS_TITLE_HOOK bool Dq9RespecSendSkills(uint32_t* sent, uint32_t* learned) {
    return g_lost_skills && *sent == 0 && *learned == 0;
}
// After a battle the points go first: 0x021F1738, r2 = that flag of HP and MP.
NDS_TITLE_HOOK void Dq9RespecSendStats(uint32_t* flag) {
    if (g_lost_skills) *flag = 1;
}

// Multiplayer, receiving: 0x021CCD40, half of a character's points are here (r0
// = its record here, not yet written; r4 = u8 bits 0-2 the character, bit 3 the
// second half, then the points of lines 0-14 or 15-26).
NDS_TITLE_HOOK void Dq9RespecArrived(uint32_t* record, uint32_t* body) {
    const bool second = bus_read_u8(*body) & 8u;
    const uint32_t first = second ? 15u : 0u, count = second ? 12u : 15u;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t points = bus_read_u8(*body + 1u + i);
        if (points < bus_read_u8(*record + kPoints + first + i))
            LoseSkills(*record, first + i, points, false);
    }
}
