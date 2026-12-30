// Battle speed (Quality of life > Battle speed, [title] battle_speed in
// settings.toml, Normal by default; also the last entry of the battle menu's
// Misc. list): a battle's timers and animations run 1.5 (Fast), 2 (Faster) or
// 3 (Fastest) times as fast. The runner's fast-forward is not involved: the game draws as
// many images as before, and the music keeps its tempo.
//
// The main loop times each pass (0x02010160) into the game's context
// (0x020F33D8), and everything that moves or waits reads its step there:
//   +0x3B4  milliseconds, times the slow motion's scale (+0x3BC)
//   +0x3B8  milliseconds, unscaled
//   +0x3C0  +0x3B4 in frames (17 ms), 20.12 fixed point
//   +0x3C4  VBlanks, at most 3
// In a battle the hook multiplies the first, third and fourth. The unscaled
// time stays the real one.
//
// The menus and the message windows step by the VBlanks, the models and the
// effects by the other two. While a menu takes input the VBlanks stay the real
// ones, so that its cursor does not run away, and everything behind it still
// moves at the battle's speed. That is overlay 26 (the command phase) in slot
// 3 with a menu on screen and no message (the game stops the menu while one is
// up, such as the one naming the enemies at the start), or the skill points
// screen on show (its overlay can stay loaded into the next battles, so that
// alone does not tell).
//
// In multiplayer the host's setting applies to everyone in its world
// (battle_multipliers.h): its guests see the Options row locked and have no
// entry in the Misc. list. A change reaches them within about a second, during
// a battle too: a turn's result does not depend on the time it takes to show.
//
// The Misc. list is state 2 of the battle's top menu (ov000 0x0217CE24, see
// config/hooks/dq9_arm9_ov000.toml): Tactics, Equipment, Line-Up, and Call to
// Arms for a multiplayer host. The speeds are shown by the same window: while
// `page` is set the hooks give the list other entries.
#include <algorithm>
#include <cstdint>
#include <cstring>

#include "battle_multipliers.h"
#include "battle_speed.h"
#include "dq9_scene.h"
#include "lang.h"
#include "title_hooks.h"
#include "title_menu.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Normal", "Fast", "Faster", "Fastest"};
constexpr uint32_t kSpeeds = sizeof(kChoices) / sizeof(kChoices[0]);
constexpr uint32_t kHalves[] = {dq9::kNormalBattleSpeed, 3, 4, 6};
static_assert(sizeof(kHalves) / sizeof(kHalves[0]) == kSpeeds, "choices");

constexpr NdsTitleSetting kBattleSpeed = {
    "battle_speed",
    "Battle speed",
    "How fast a battle's animations and timers run. Also under Misc. in battle.",
    0, kSpeeds - 1, 1,
    kChoices, kSpeeds, nullptr,
    0,
};

const int kBattleSpeedId = nds_title_setting_register(&kBattleSpeed);

uint32_t Valid(int value) {
    return value > 0 && value < static_cast<int>(kSpeeds)
               ? static_cast<uint32_t>(value) : 0u;
}

constexpr uint32_t kPassMs = 0x3B4u;
constexpr uint32_t kPassFrames = 0x3C0u;
constexpr uint32_t kPassVblanks = 0x3C4u;
// Some readers keep the fixed-point frames in 16 signed bits: just under 8.
constexpr uint32_t kMaxFrames = 0x7FFFu;
constexpr uint32_t kMaxMs = 135u;
constexpr uint32_t kMaxVblanks = 8u;

// `carry` keeps the half left over for the next pass: at 60 images a second a
// pass is a single VBlank, which 1.5 times would otherwise leave as it is.
void Scale(uint32_t address, uint32_t halves, uint32_t limit, uint32_t& carry) {
    const uint32_t value = bus_read_u32(address);
    const uint32_t scaled = value * halves + carry;
    carry = scaled % dq9::kNormalBattleSpeed;
    bus_write_u32(address, std::min(scaled / dq9::kNormalBattleSpeed,
                                    std::max(value, limit)));
}

// The panel manager while a command menu is on screen, otherwise 0: one of its
// windows is open, or a party member's panel is the tall one, choosing
// commands (the layout is described in screen_layouts.cpp).
uint32_t CommandMenuOpen() {
    constexpr uint32_t kControl = 1708u, kPanelManager = 14176u;
    constexpr uint32_t kWindows = 644u, kWindowSize = 224u, kWindowFlags = 197u;
    constexpr uint32_t kPanels = 2392u, kPanelSize = 1096u;
    constexpr uint32_t kPanelMember = 76u, kPanelFlags = 36u;
    constexpr uint8_t kOpen = 1u, kTall = 4u;
    const uint32_t task = dq9::BattleTask();
    if (!task || task + kControl + 4u > 0x02400000u) return 0;
    const uint32_t control = bus_read_u32(task + kControl);
    if (control < 0x02000000u ||
        control + kPanelManager + kPanels + 4u * kPanelSize > 0x02400000u)
        return 0;
    const uint32_t manager = control + kPanelManager;
    for (uint32_t i = 0; i < 7u; ++i)
        if (bus_read_u8(manager + kWindows + i * kWindowSize + kWindowFlags) & kOpen)
            return manager;
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t panel = manager + kPanels + i * kPanelSize;
        if (bus_read_u32(panel + kPanelMember) < 4u &&
            (bus_read_u8(panel + kPanelFlags) & kTall))
            return manager;
    }
    return 0;
}

// Whether a message is on screen, other than one asking to choose from a list.
// The message manager is *(*(0x020421BC) + 28) (0x020421B0): +0x998 a message
// is up, +0x9A0 its state, 6 while it shows a list.
bool MessageUp() {
    constexpr uint32_t kOwnerLiteral = 0x020421BCu, kManager = 28u;
    constexpr uint32_t kShown = 0x998u, kState = 0x9A0u, kChoiceState = 6u;
    const uint32_t owner = bus_read_u32(kOwnerLiteral);
    const uint32_t manager = owner ? bus_read_u32(owner + kManager) : 0u;
    return manager && bus_read_u32(manager + kShown) != 0u &&
           bus_read_u32(manager + kState) != kChoiceState;
}

// Whether a menu takes input now.
bool MenuActive() {
    return dq9::BattleSkillPoints() || dq9::BattleCommandMenu() != 0u;
}

// ---- The Misc. list -----------------------------------------------------

// The top menu's object: its cursor in the Misc. list, the frames since the
// list opened (it takes no choice before the fifth), and "draw the window
// again" (cleared at the start of each step).
constexpr uint32_t kMiscCursor = 0x1D6Au;  // s8
constexpr uint32_t kFramesOpen = 0x956u;   // u8
constexpr uint32_t kRedraw = 0x118u;       // u32

// The window's text is built in a buffer of 0x960 bytes, cleared first and
// far from full with five entries: our entry's text is put at its end.
constexpr uint32_t kTextInBuffer = 0x900u;
constexpr uint32_t kTextSize = 0x60u;

// The next window's fields: s16 width and height in tiles, the first entry's
// y and the entries' spacing in pixels.
constexpr uint32_t kWidth = 0xA0u, kHeight = 0xA2u;
constexpr uint32_t kFirstY = 0xAAu, kSpacing = 0xAEu;

struct Misc {
    uint32_t game_entries = 3;  // the game's own, before ours
    bool page = false;          // the speeds are shown instead
};

Misc g_misc;

// A guest cannot change the host's speed: the list stays the game's.
uint32_t Entries() {
    if (dq9::VisitingAnotherWorld()) return g_misc.game_entries;
    return g_misc.page ? kSpeeds : g_misc.game_entries + 1u;
}

const char* EntryText(uint32_t index) {
    const uint32_t language = dq9::TextLanguage();
    if (!g_misc.page) return dq9::Tr("battle_menu", "speed", language);
    switch (index) {
        case 0: return dq9::Tr("battle_menu", "normal", language);
        case 1: return dq9::Tr("battle_menu", "fast", language);
        case 2: return dq9::Tr("battle_menu", "faster", language);
        default: return dq9::Tr("battle_menu", "fastest", language);
    }
}

// Letters of a text, a <tag> as one.
size_t Letters(const char* text) {
    size_t count = 0;
    bool tag = false;
    for (; *text; ++text) {
        if (*text == '<') tag = true;
        if (!tag || *text == '>') ++count;
        if (*text == '>') tag = false;
    }
    return count;
}

// Shows the list's other page in the window that is open, with the cursor on
// `cursor`.
void Show(uint32_t menu, bool page, uint32_t cursor) {
    g_misc.page = page;
    bus_write_u8(menu + kMiscCursor, static_cast<uint8_t>(cursor));
    bus_write_u8(menu + kFramesOpen, 0u);
    bus_write_u32(menu + kRedraw, 1u);
}

}  // namespace

uint32_t dq9::BattleCommandMenu() {
    constexpr uint32_t kBattleSlot = 3;
    constexpr int kCommandOverlay = 26;
    if (LoadedOverlay(kBattleSlot) != kCommandOverlay || MessageUp()) return 0;
    return CommandMenuOpen();
}

uint32_t dq9::BattleSpeedSetting() {
    return Valid(nds_title_setting_value(kBattleSpeedId));
}

uint32_t dq9::BattleSpeedInUse() {
    // The host's last word, kept while its messages do not get through.
    static uint32_t host = 0;
    if (!VisitingAnotherWorld()) {
        host = 0;
        return BattleSpeedSetting();
    }
    const int value = HostBattleSpeed();
    if (value >= 0) host = Valid(value);
    return host;
}

uint32_t dq9::BattleSpeedHalves() {
    const uint32_t speed = BattleSpeedInUse();
    // InBattle alone is also true on the other screens with the 3D on the top
    // LCD: the character editor, the Defeated Monster List.
    return InBattle() && BattleTask() ? kHalves[speed] : kNormalBattleSpeed;
}

// At 0x02010208, the end of 0x02010160: r4 = the context, its times set.
NDS_TITLE_HOOK void Dq9BattleSpeedTime(uint32_t* r4) {
    static uint32_t ms_carry = 0, frames_carry = 0, vblanks_carry = 0;
    const uint32_t halves = dq9::BattleSpeedHalves();
    if (halves == dq9::kNormalBattleSpeed) {
        ms_carry = frames_carry = vblanks_carry = 0;
        return;
    }
    Scale(*r4 + kPassMs, halves, kMaxMs, ms_carry);
    Scale(*r4 + kPassFrames, halves, kMaxFrames, frames_carry);
    if (MenuActive())
        vblanks_carry = 0;
    else
        Scale(*r4 + kPassVblanks, halves, kMaxVblanks, vblanks_carry);
}

// At 0x0217CCFC: Misc. was chosen, its list opens next.
NDS_TITLE_HOOK void Dq9BattleMiscOpen() { g_misc.page = false; }

// At 0x02177500, the Misc. window's size is set: r4 = the window manager. The
// game's window for 3 entries is as tall as the one for 4, with the entries
// further apart. A long name of ours needs a wider one.
NDS_TITLE_HOOK void Dq9BattleMiscSize(uint32_t* r4) {
    // The host's list is the one the game spaced for 4.
    g_misc.game_entries = bus_read_u16(*r4 + kFirstY) == 4u ? 4u : 3u;
    if (dq9::VisitingAnotherWorld()) return;
    bus_write_u16(*r4 + kFirstY, 4u);
    bus_write_u16(*r4 + kSpacing, 11u);
    if (g_misc.game_entries == 4u) bus_write_u16(*r4 + kHeight, 9u);
    if (Letters(dq9::Tr("battle_menu", "speed", dq9::TextLanguage())) > 15u)
        bus_write_u16(*r4 + kWidth, 12u);
}

// At 0x0217C72C, the list's cursor is set up: r7 = its entries.
// At 0x0217761C, its text is built: r7 = the same.
NDS_TITLE_HOOK void Dq9BattleMiscCount(uint32_t* r7) {
    g_misc.game_entries = *r7;
    *r7 = Entries();
}

// At 0x02177640: r0 = the text of entry r8 (none for ours), r9 = the buffer.
NDS_TITLE_HOOK void Dq9BattleMiscLabel(uint32_t* r0, uint32_t* r8, uint32_t* r9) {
    if (!g_misc.page && *r8 != g_misc.game_entries) return;
    const char* text = EntryText(*r8);
    const uint32_t address = *r9 + kTextInBuffer;
    const uint32_t length = std::min<uint32_t>(
        static_cast<uint32_t>(std::strlen(text)), kTextSize - 1u);
    for (uint32_t i = 0; i < length; ++i)
        bus_write_u8(address + i, static_cast<uint8_t>(text[i]));
    bus_write_u8(address + length, 0u);
    *r0 = address;
}

// At 0x0217CF54: r1 = the entry chosen, r9 = the menu, r8 and r7 = the other
// arguments of 0x0217C638. True goes to its call, which sets the list's
// cursor up again; the window is drawn again at the end of the menu's step.
NDS_TITLE_HOOK bool Dq9BattleMiscChoose(uint32_t* r0, uint32_t* r1, uint32_t* r2,
                                        uint32_t* r7, uint32_t* r8, uint32_t* r9) {
    if (dq9::VisitingAnotherWorld()) return false;
    if (g_misc.page) {
        if (*r1 < kSpeeds)
            nds_title_menu_set("title.battle_speed", static_cast<int>(*r1));
        Show(*r9, false, g_misc.game_entries);
    } else if (*r1 == g_misc.game_entries) {
        Show(*r9, true, dq9::BattleSpeedSetting());
    } else {
        return false;
    }
    *r0 = *r9;
    *r1 = *r8;
    *r2 = *r7;
    return true;
}

// At 0x0217D2C8: r0 != 0 when B closes the list. From the speeds it goes back
// to Misc. instead, by the same call.
NDS_TITLE_HOOK bool Dq9BattleMiscBack(uint32_t* r0, uint32_t* r1, uint32_t* r2,
                                      uint32_t* r7, uint32_t* r8, uint32_t* r9) {
    if (*r0 == 0u || !g_misc.page) return false;
    Show(*r9, false, g_misc.game_entries);
    *r0 = *r9;
    *r1 = *r8;
    *r2 = *r7;
    return true;
}
