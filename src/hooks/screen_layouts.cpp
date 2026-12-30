// Screen layouts per game mode: some modes force both screens stacked at the
// same size, whatever Display > screen_layout says (the single-screen layout
// is the one that changes; the others already show both).
//
// The title screen (dq9::TitleScreen: the boot logos, the menu and the
// fade-out after Continue) uses both screens, so it is shown as on the DS,
// the top screen above the touchscreen. So are the story movies, which play
// on both screens too (dq9::MoviePlaying). Add a mode to Wanted() to give
// it the same layout.
//
// In battle the second screen stays below the main one in a portrait window,
// where the overworld and the other scenes put it above.
//
// Display > 2nd screen pos.: Over draws the second screen over the main
// one instead, see-through, in its bottom-left corner: in the field the map
// (the top LCD) at a third of the main screen's size, in battle the commands
// and the party (the bottom LCD) at half its size, over the 3D (at the
// default Display > 2nd screen size, 30%; the others scale it, the battle's
// in a portrait window only). Its fill is
// see-through, its white frames and letters solid. Elsewhere (the title, the
// pages that move the 3D to the top LCD) the second screen stays beside.
//
// With Over, the battle and the overworld (the camp menu too, drawn over
// the field) also fill the window at any shape: the main screen widens to
// it (title_settings.h, nds_title_set_wide_query): wider or, with the HD
// renderer, taller. The 2D stays at its size in the middle, the second screen in the window's bottom-left. The
// full-screen pages, the title and the movies keep the DS's 4:3.
//
// Start hides and shows the field's map (dq9::ToggleFieldMap, from the pad
// update in mouse_menus.cpp).
//
// In battle the commands screen is cut into the party's panels, in two
// columns of two in the bottom corners, in the party's order (down the left
// column, then the right), without the wood around them: whole
// while someone chooses commands, only their names and HP/MP while the
// actions play. Display > Battle stats pos. puts those in one column in the
// bottom-left or bottom-right corner instead, in both phases (Center keeps
// the two columns). A submenu across the panels (spells, items) goes between the
// columns on its own, the panels keeping what is left of it (one piece with
// them when it covers their names too); a window with no panels (the results) goes at the top in
// the middle. Only what is inside the panels' and windows' white frames is
// drawn (OutsideFrames). In a main screen taller than wide (a portrait
// window) the commands screen is drawn whole instead, as on the DS, at the
// bottom in the middle.
//
// While the party uses one of the abilities the quests' scrolls give (the
// last of each skill line: Gigagash, Big Banga...) or a Co-op de Grace, all of
// that fades out and comes back when the animation is over
// (ShowcaseActionPlaying). They are not there either until the battle's
// opening message is gone (OpeningMessage), nor while a beaten legacy boss may
// level up (LegacyBossLevelling).
//
// The panels come from the battle's panel manager, ctrl+14176 (ov000
// 0x02160F08), ctrl being *(*(*(0x020F33D8) + 0x3718) + 1708) (as ov000
// 0x021700DC finds it):
// - +108: s8[4], the panels' order on screen (indices into the records);
// - +2392: four 1096-byte panel records: +76 s32 the party member (-1: no
//   panel), +68 / +72 s32 x / y in pixels, +36 bit 2 the tall panel, the
//   one choosing commands. 0x02174B14 lays them out: x 0, from y 0 down
//   when one is tall, else from y 32, 72 rows tall or 40;
// - +644: seven arm9 windows (224 bytes, owner at +392): +168 / +170 w / h,
//   +172 / +174 x / y, s16 tiles, +197 bit 0 open.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

#include "net/netplay_chat.h"
#include "title_hooks.h"
#include "title_settings.h"

#include "dq9_scene.h"

namespace {

constexpr uint32_t kMainMode = 0x020F33D8 + 4;
constexpr uint8_t kTitleMode = 6;

// The title screen is judged at G3_SwapBuffers, where the overlay slots are
// consistent: the frontend thread reading them mid-load flickered between
// layouts during the fade-out. The mode byte is a single byte, safe to read
// at any time, so the boot and the menu follow it at once.
std::atomic<bool> g_title_at_swap{false};
std::atomic<bool> g_battle_at_swap{false};
// The game proper, not one of its full-screen pages: where the second screen
// may go over the main one. Battles have no such pages, and the page tests
// (overlay slots, BG and blend registers) can match a battle's effects for a
// frame, which flipped the layout back and forth: a battle is never one.
std::atomic<bool> g_over_at_swap{false};
// The battle or the field, not a full-screen page: the scenes the main
// screen widens in. Debounced: each change resizes the 3D, and a test that
// matches for a frame or two would flicker.
std::atomic<bool> g_wide_at_swap{false};
constexpr int kWideSettleSwaps = 6;
// The player hid the field's map (Start). Not saved: every run starts with it
// shown.
std::atomic<bool> g_map_hidden{false};
// The top LCD holds the field's map, not a menu's own page, so it may be
// hidden. Debounced as the wide layout.
std::atomic<bool> g_field_map_at_swap{false};
constexpr int kFieldMapSettleSwaps = 6;

// Always shown in multiplayer: Start opens the chat there, so it could not
// bring the map back.
bool MapHidden() {
    return g_map_hidden.load(std::memory_order_relaxed) &&
           !nds_netplay_chat_reachable() &&
           g_field_map_at_swap.load(std::memory_order_relaxed);
}

// The field walk, a message box over it, the treasure search, and a battle's
// way in and out: engine A's BG1CNT tells them from the camp menu and the
// shops, which show things on the top LCD (dq9_scene.h).
bool ShowsFieldMap() {
    if (!dq9::FieldLoaded()) return false;
    if (dq9::BattleTask() != 0 || dq9::TreasureSearch()) return true;
    const uint16_t bg1 = bus_read_u16(0x0400000A);
    return bg1 == 0x0004 || bg1 == 0x0D08 || bg1 == 0x0D09;
}

// Called once per presented frame on the frontend thread. The movie is read
// here, not at the swap: it may draw no 3D, so no swap would see it.
bool Wanted() {
    return bus_read_u8(kMainMode) == kTitleMode ||
           g_title_at_swap.load(std::memory_order_relaxed) ||
           dq9::MoviePlaying();
}

// The story movies keep the two screens a little apart; the title screen
// keeps them together, as on the DS.
constexpr int kMovieGap = 16;  // LCD pixels
int StackedGap() { return dq9::MoviePlaying() ? kMovieGap : 0; }

// Called once per presented frame on the frontend thread. Judged at the swap
// like the title, since the overlay slots are inconsistent mid-load.
bool InsetBelow() { return g_battle_at_swap.load(std::memory_order_relaxed); }

// The Krak Pot (overlay 6 in slot 0; with the records overlay in slot 1 it is
// the Alchenomicon instead) routes engine A, the pot's 3D, to the top LCD,
// which would make it the main screen: its menus are on the touchscreen, so
// that one stays the main screen. Overlay 6 stays loaded after the pot
// closes, so only while engine A is on top (InBattle's test). The Attributes
// page (dq9::AttributesPage) is the same: its menu is on the touchscreen too,
// and so is the skill points menu after a battle (dq9::BattleSkillPoints).
// Judged at the swap and debounced, as the wide layout: a frame that tests
// otherwise flipped the screens.
std::atomic<bool> g_touch_main_at_swap{false};
constexpr int kTouchMainSettleSwaps = 8;

int MainScreen() {
    return g_touch_main_at_swap.load(std::memory_order_relaxed) ? 1 : -1;
}

constexpr int kBeside = 0;
constexpr int kOver = 1;
constexpr const char* kPlaceChoices[] = {"Beside", "Over"};
constexpr int kPlaceValues[] = {kBeside, kOver};

constexpr NdsTitleSetting kSecondScreenOver = {
    "second_screen_over",
    "2nd screen pos.",
    "Over draws the other screen see-through in a corner: the map in the "
    "field, the commands in battle.",
    0, 1, 1,
    kPlaceChoices, sizeof(kPlaceChoices) / sizeof(kPlaceChoices[0]),
    kPlaceValues,
    kOver,
};

const int kSecondScreenOverId = nds_title_setting_register(&kSecondScreenOver);

// Where the party's names and HP/MP go while the actions play (landscape,
// with Over): one column on the left or right, or split in the corners.
constexpr int kStatsLeft = 0;
constexpr int kStatsCenter = 1;
constexpr int kStatsRight = 2;
constexpr const char* kStatsChoices[] = {"Left", "Center", "Right"};
constexpr int kStatsValues[] = {kStatsLeft, kStatsCenter, kStatsRight};

constexpr NdsTitleSetting kBattleStatsPos = {
    "battle_stats_pos",
    "Battle stats pos.",
    "Where the party's stats go while the actions play.",
    0, 2, 1,
    kStatsChoices, sizeof(kStatsChoices) / sizeof(kStatsChoices[0]),
    kStatsValues,
    kStatsCenter,
};

const int kBattleStatsPosId = nds_title_setting_register(&kBattleStatsPos);

// How solid the see-through screen's fill is, in percent: the field's map and
// the battle's commands each have their own.
constexpr NdsTitleSetting kMapOpacity = {
    "map_opacity",
    "Map opacity",
    "How solid the map is when drawn over the field.",
    25, 100, 25,
    nullptr, 0, nullptr,
    50,
};
constexpr NdsTitleSetting kBattleOpacity = {
    "battle_opacity",
    "Battle opacity",
    "How solid the commands are when drawn over the battle.",
    25, 100, 25,
    nullptr, 0, nullptr,
    75,
};

const int kMapOpacityId = nds_title_setting_register(&kMapOpacity);
const int kBattleOpacityId = nds_title_setting_register(&kBattleOpacity);

// Which corner of the main screen the field's map sits in (the battle's
// commands stay in the bottom-left).
constexpr const char* kCornerChoices[] = {"Bottom left", "Bottom right",
                                          "Top left", "Top right"};

constexpr NdsTitleSetting kMapCorner = {
    "map_corner",
    "Map position",
    "The corner of the screen the map is drawn in over the field.",
    0, 3, 1,
    kCornerChoices, sizeof(kCornerChoices) / sizeof(kCornerChoices[0]),
    nullptr,
    0,
};

const int kMapCornerId = nds_title_setting_register(&kMapCorner);

constexpr int kMapPercent = 33;      // the field's map: a third
constexpr int kBattlePercent = 50;   // the battle's commands: half
// The fill's alpha, of 255, from Display > Screen layout > Map / Battle opacity.
uint32_t Fill(int setting_id) {
    return uint32_t(nds_title_setting_value(setting_id)) * 255 / 100;
}

// `fill` for the fill, rising to solid for the near-white frames and letters
// (the darkest channel from 80% to 92% white). A black screen (a fade, the
// battle's way in) is left out whole.
void SeeThrough(const uint32_t* pixels, int width, uint32_t* out,
                uint32_t fill) {
    const size_t count = size_t(width) * 192;
    bool blank = true;
    for (size_t i = 0; i < count && blank; ++i)
        blank = (pixels[i] & 0xFFFFFFu) == 0;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t rgb = pixels[i] & 0xFFFFFFu;
        uint32_t alpha = 0;
        if (!blank) {
            const uint32_t low = std::min({rgb >> 16, (rgb >> 8) & 0xFFu,
                                           rgb & 0xFFu});
            constexpr uint32_t kFrom = 204, kTo = 235;
            const uint32_t t = low <= kFrom ? 0
                : low >= kTo ? 256 : (low - kFrom) * 256 / (kTo - kFrom);
            const uint32_t smooth = t * t * (768 - 2 * t) / 65536;  // 0..256
            alpha = fill + (255 - fill) * smooth / 256;
        }
        out[i] = alpha << 24 | rgb;
    }
}

// The battle's panels and windows are each framed by a near-white line
// (grey while dimmed behind a submenu) around a dark fill; the wood and the
// panels' surround outside them are not drawn. Everything reachable from the
// screen's edges without crossing a frame or a fill pixel gets alpha 0. The
// fill stops it too: the frames have gaps (at their rounded corners) that let
// it into the boxes, which then lost their fill.
//
// A fade to black multiplies every colour, so the thresholds follow the
// screen's brightest channel (the frames' white, 248, when not faded): the
// faded wood, darker than the fill's unfaded limit, still gets cleared.
constexpr uint32_t kWhite = 248;
uint32_t g_peak = kWhite;

uint32_t Level(uint32_t value) { return value * g_peak / kWhite; }

bool FramePixel(uint32_t rgb) {
    const uint32_t r = rgb >> 16 & 0xFFu, g = rgb >> 8 & 0xFFu, b = rgb & 0xFFu;
    const uint32_t low = std::min({r, g, b}), high = std::max({r, g, b});
    return low >= Level(140) && high - low <= Level(40);
}

// The boxes' dark fill (and the letters' shadows), darker than any of the
// wood, gold or light green around them.
bool FillPixel(uint32_t rgb) {
    const uint32_t r = rgb >> 16 & 0xFFu, g = rgb >> 8 & 0xFFu, b = rgb & 0xFFu;
    return std::max({r, g, b}) <= Level(96);
}

// The holes in the letters (b, B, A, 6...) are closed off by the white
// strokes, so the flood never reaches them even when it clears all around
// them: they stayed as dark specks. A small region the flood missed takes
// what is just across its strokes: cleared when most of that was. `seen` is
// the flood's (1: cleared); this marks the regions it looks at with 2.
void ClearedHoles(const uint32_t* pixels, int width, uint32_t* out,
                  std::vector<uint8_t>& seen) {
    constexpr size_t kMaxHole = 24;  // pixels: a letter's hole, not a box
    const int count = width * 192;
    static std::vector<int> hole, stack;
    const auto frame = [&](int i) { return FramePixel(pixels[i] & 0xFFFFFFu); };
    const auto neighbours = [&](int i, auto&& visit) {
        const int x = i % width;
        if (x > 0) visit(i - 1);
        if (x + 1 < width) visit(i + 1);
        if (i >= width) visit(i - width);
        if (i + width < count) visit(i + width);
    };
    for (int start = 0; start < count; ++start) {
        if (seen[size_t(start)] || frame(start)) continue;
        // The region: the pixels the flood missed, joined to this one.
        hole.clear();
        stack.assign(1, start);
        seen[size_t(start)] = 2;
        bool small = true;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            if (hole.size() < kMaxHole + 1) hole.push_back(i);
            else small = false;
            neighbours(i, [&](int j) {
                if (seen[size_t(j)] || frame(j)) return;
                seen[size_t(j)] = 2;
                stack.push_back(j);
            });
        }
        if (!small || hole.size() > kMaxHole) continue;
        // Across its strokes: straight out from each of its pixels, past up
        // to 3 frame pixels, to the first pixel that is not one.
        int cleared = 0, kept = 0;
        constexpr int kDx[] = {-1, 1, 0, 0}, kDy[] = {0, 0, -1, 1};
        for (const int i : hole) {
            for (int d = 0; d < 4; ++d) {
                int x = i % width, y = i / width, steps = 0;
                do {
                    x += kDx[d];
                    y += kDy[d];
                    ++steps;
                } while (x >= 0 && x < width && y >= 0 && y < 192 &&
                         steps <= 3 && frame(y * width + x));
                if (steps == 1 || steps > 3 || x < 0 || x >= width || y < 0 ||
                    y >= 192)
                    continue;  // inside the region, or no stroke out there
                const int across = y * width + x;
                if (seen[size_t(across)] == 1) ++cleared;
                else if (std::find(hole.begin(), hole.end(), across) ==
                         hole.end())
                    ++kept;
            }
        }
        if (cleared > kept)
            for (const int i : hole) out[i] &= 0x00FFFFFFu;
    }
}

void OutsideFrames(const uint32_t* pixels, int width, uint32_t* out) {
    const int count = width * 192;
    uint32_t peak = 0;
    for (int i = 0; i < count; ++i) {
        const uint32_t rgb = pixels[i];
        peak = std::max({peak, rgb >> 16 & 0xFFu, rgb >> 8 & 0xFFu,
                         rgb & 0xFFu});
    }
    // Faded nearly to black: nothing left to show.
    constexpr uint32_t kDarkPeak = 32;
    if (peak < kDarkPeak) {
        for (int i = 0; i < count; ++i) out[i] &= 0x00FFFFFFu;
        return;
    }
    g_peak = std::min(peak, kWhite);
    static std::vector<uint8_t> seen;
    static std::vector<int> stack;
    seen.assign(size_t(count), 0);
    stack.clear();
    const auto push = [&](int i) {
        const uint32_t rgb = pixels[i] & 0xFFFFFFu;
        if (seen[size_t(i)] || FramePixel(rgb) || FillPixel(rgb)) return;
        seen[size_t(i)] = 1;
        stack.push_back(i);
    };
    for (int x = 0; x < width; ++x) {
        push(x);
        push(191 * width + x);
    }
    for (int y = 0; y < 192; ++y) {
        push(y * width);
        push(y * width + width - 1);
    }
    while (!stack.empty()) {
        const int i = stack.back();
        stack.pop_back();
        out[i] &= 0x00FFFFFFu;
        const int x = i % width;
        if (x > 0) push(i - 1);
        if (x + 1 < width) push(i + 1);
        if (i >= width) push(i - width);
        if (i + width < count) push(i + width);
    }
    ClearedHoles(pixels, width, out, seen);
}

// The battle's panels and windows on the commands screen, read at the swap
// (SampleScreenLayout) and cut up on the frontend thread.
struct BattleHud {
    bool valid = false;
    int panels = 0;
    int panel_x[4]{}, panel_y[4]{}, panel_h[4]{};
    bool tall = false;      // someone chooses commands
    bool across = false;    // a window across the panels (spells, items)
    bool windows = false;   // any window open
    int win_x0 = 0, win_y0 = 0, win_x1 = 0, win_y1 = 0;  // their bounds
    bool panel_tall[4]{};
    // With a window across the panels, the submenu: the windows reaching as
    // far right as the across ones (its list and its description).
    int sub_x0 = 0, sub_y0 = 0, sub_x1 = 0, sub_y1 = 0;
    int subs = 0;
    int sub_rect[7][4]{};  // its windows: x0, y0, x1, y1
    // While no one chooses commands, the results (experience...) over the
    // panels: the windows starting left of the commands (the results at 32;
    // the last chooser's windows stay open, not shown, at 72 and 112).
    bool results = false;
    int res_x0 = 0, res_y0 = 0, res_x1 = 0, res_y1 = 0;
};

constexpr int kResultsMaxX = 64;
// The results' fill alpha, of 255 (75%), not Battle opacity's.
constexpr uint32_t kResultsFill = 75 * 255 / 100;

std::mutex g_hud_mutex;
BattleHud g_hud;

bool InMainRam(uint32_t addr, uint32_t size) {
    return addr >= 0x02000000u && addr + size <= 0x02400000u;
}

// The battle's ctrl (see the top), or 0 when its first `size` bytes are not
// in main RAM.
uint32_t BattleCtrl(uint32_t size) {
    constexpr uint32_t kGame = 0x020F33D8;
    const uint32_t game = bus_read_u32(kGame);
    if (!InMainRam(game, 0x3720)) return 0;
    const uint32_t battle = bus_read_u32(game + 0x3718);
    if (!InMainRam(battle, 1712)) return 0;
    const uint32_t ctrl = bus_read_u32(battle + 1708);
    return InMainRam(ctrl, size) ? ctrl : 0;
}

// The action ids of the abilities given by the scrolls (the 0-point entry of
// each skill line; the other lines' are passive), and of the Co-op de Graces.
bool ShowcaseAction(uint32_t action) {
    switch (action) {
        case 68:   // Gigagash
        case 74:   // Lightning Storm
        case 80:   // Persecutter
        case 84:   // Zing Stick
        case 91:   // Serpent's Bite
        case 96:   // Counter Wait
        case 102:  // Hand of God
        case 108:  // Hustle Dance
        case 114:  // Whopper Chop
        case 120:  // Big Banga
        case 127:  // Gigathrow
        case 133:  // Shining Shot
        case 145:  // Miracle Moon
        case 154:  // Wave of Relief
        case 159:  // Weakening Wave
        case 187:  // Solar Flair
        case 196:  // Gritty Ditty
        case 479:  // Gold Rush
        case 533:  // Twocus Pocus
        // Co-op de Graces
        case 517:  // Quadraslash
        case 522:  // Electro Light
        case 523:  // Omnipotense
        case 524:  // Haulellujah
        case 525:  // Soul Asylum
        case 530:  // Cast Away
            return true;
        default:
            return false;
    }
}

// Whether a party member's ShowcaseAction is being played. Overlay 25 plays
// the round's actions one by one (0x021DB090), ctrl+3756 being the step: 1
// between actions, 4 loading the action's script, 2 and 6 getting ready, 3
// running it until everyone is still again (0x021DC590), 5 without a script.
// The action's record is the one at ctrl+30476, or else number ctrl+21976 of
// the 40-byte ones at *(ctrl+668)+33308 (0x02160F20): u16 the action id, +16
// who acts, whose u16 +32 is the actor id (0..3 the party).
bool ShowcaseActionPlaying() {
    constexpr uint32_t kActionSlot = 3;
    constexpr int kActionOverlay = 25;
    constexpr uint32_t kStep = 3756, kFirstStep = 2, kLastStep = 6;
    constexpr uint32_t kRecord = 30476, kIndex = 21976;
    constexpr uint32_t kRound = 668, kRecords = 33308, kRecordSize = 40;
    constexpr uint32_t kMaxRecords = 64;  // a sanity bound
    if (dq9::LoadedOverlay(kActionSlot) != kActionOverlay) return false;
    const uint32_t ctrl = BattleCtrl(kRecord + 4);
    if (!ctrl) return false;
    const uint32_t step = bus_read_u32(ctrl + kStep);
    if (step < kFirstStep || step > kLastStep) return false;
    uint32_t record = bus_read_u32(ctrl + kRecord);
    if (!record) {
        const uint32_t round = bus_read_u32(ctrl + kRound);
        const uint32_t index = bus_read_u32(ctrl + kIndex);
        if (!round || index >= kMaxRecords) return false;
        record = round + kRecords + index * kRecordSize;
    }
    if (!InMainRam(record, kRecordSize)) return false;
    if (!ShowcaseAction(bus_read_u16(record))) return false;
    const uint32_t source = bus_read_u32(record + 16);
    return InMainRam(source, 34) && bus_read_u16(source + 32) <= 3;
}

// The battle's opening message ("A group of ... appears!") is still to come
// or on screen. The byte ctrl+3765 is set with the battle (0x021604AC) and
// cleared when overlay 26 opens the message (0x021D9D48); the game opens the
// commands only once it is closed. Overlay 25 plays the actions: nothing is
// hidden for its messages.
bool OpeningMessage() {
    constexpr uint32_t kBattleSlot = 3, kPending = 3765;
    constexpr int kActionOverlay = 25, kCommandOverlay = 26;
    const int overlay = dq9::LoadedOverlay(kBattleSlot);
    if (overlay == kActionOverlay) return false;
    const uint32_t ctrl = BattleCtrl(kPending + 1);
    if (ctrl && bus_read_u8(ctrl + kPending) != 0) return true;
    return overlay == kCommandOverlay && dq9::PlainMessageUp();
}

// A beaten legacy boss is back on screen, to take the battle's experience for
// a level: the battle is over, so the party's stats are in the way. Overlay 23
// runs the end of a battle (0x021ED9F8), ctrl+3756 being the step: 4 the boss's
// (0x021EF6F4, a legacy boss's battle only), 5 the experience's sharing, 6 to
// 10 the results and the level-ups, which are on the commands screen, 11 on the
// gold, the items and the rest, in the main screen's messages. With the
// experience given, 5 goes straight to 11: the stats stay hidden to the end.
// Called at every swap.
bool LegacyBossLevelling() {
    constexpr uint32_t kBattleSlot = 3;
    constexpr int kEndOverlay = 23;
    constexpr uint32_t kStep = 3756;
    constexpr uint32_t kBoss = 4, kShare = 5, kGold = 11;
    static bool levelling = false;
    const uint32_t ctrl = dq9::LoadedOverlay(kBattleSlot) == kEndOverlay
        ? BattleCtrl(kStep + 4) : 0;
    const uint32_t step = ctrl ? bus_read_u32(ctrl + kStep) : 0;
    if (step == kBoss || step == kShare) levelling = true;
    else if (step < kGold) levelling = false;
    return levelling;
}

std::atomic<bool> g_hide_hud_at_swap{false};

// How much of the battle's panels to show, 0..255: fades out while a
// ShowcaseAction plays, the opening message is up or a legacy boss levels up,
// and back in after it.
// Once per presented frame, on the frontend thread.
struct Fade {
    using Clock = std::chrono::steady_clock;
    float shown = 1.0f;
    Clock::time_point last = Clock::now();

    uint32_t Step(bool hide) {
        constexpr float kFadeOutSeconds = 0.2f, kFadeInSeconds = 0.12f;
        const Clock::time_point now = Clock::now();
        const float seconds = std::chrono::duration<float>(now - last).count();
        last = now;
        shown = hide ? std::max(shown - seconds / kFadeOutSeconds, 0.0f)
                     : std::min(shown + seconds / kFadeInSeconds, 1.0f);
        return uint32_t(std::lround(shown * 255));
    }
};

uint32_t HudShown() {
    static Fade fade;
    return fade.Step(g_hide_hud_at_swap.load(std::memory_order_relaxed));
}

// The same for the field's map, hidden and shown by the player.
uint32_t MapShown() {
    static Fade fade;
    return fade.Step(MapHidden());
}

// Scales the alpha SeeThrough gave the pixels by `shown`, 0..255.
void ApplyShown(uint32_t* out, int width, uint32_t shown) {
    if (shown >= 255) return;
    for (size_t i = 0; i < size_t(width) * 192; ++i)
        out[i] = (out[i] >> 24) * shown / 255 << 24 | (out[i] & 0xFFFFFFu);
}

BattleHud ReadBattleHud() {
    BattleHud hud;
    constexpr uint32_t kPanelManager = 14176;
    constexpr uint32_t kRecordSize = 1096;
    const uint32_t ctrl = BattleCtrl(kPanelManager + 2392 + 4 * kRecordSize);
    if (!ctrl) return hud;
    const uint32_t m = ctrl + kPanelManager;
    for (uint32_t i = 0; i < 4; ++i) {
        const int index = static_cast<int8_t>(bus_read_u8(m + 108 + i));
        if (index < 0 || index > 3) continue;
        const uint32_t record = m + 2392 + uint32_t(index) * kRecordSize;
        const int32_t member = static_cast<int32_t>(bus_read_u32(record + 76));
        if (member < 0 || member > 3) continue;
        const int32_t x = static_cast<int32_t>(bus_read_u32(record + 68));
        const int32_t y = static_cast<int32_t>(bus_read_u32(record + 72));
        const bool tall = (bus_read_u8(record + 36) & 4) != 0;
        const int h = tall ? 72 : 40;
        if (x < -256 || x > 256 || y < 0 || y + h > 192) return hud;
        hud.panel_x[hud.panels] = x;
        hud.panel_y[hud.panels] = y;
        hud.panel_h[hud.panels] = h;
        hud.panel_tall[hud.panels] = tall;
        hud.tall = hud.tall || tall;
        ++hud.panels;
    }
    struct Rect {
        int x0, y0, x1, y1;
        bool across;
    };
    Rect rects[7]{};
    int opened = 0;
    for (uint32_t i = 0; i < 7; ++i) {
        const uint32_t window = m + 644 + 224 * i;
        // Bit 0x20: open but hidden (the skill's description while its target
        // is chosen), the panels showing through it.
        if ((bus_read_u8(window + 197) & 0x21) != 1) continue;
        const int w = static_cast<int16_t>(bus_read_u16(window + 168)) * 8;
        const int h = static_cast<int16_t>(bus_read_u16(window + 170)) * 8;
        const int x = static_cast<int16_t>(bus_read_u16(window + 172)) * 8;
        const int y = static_cast<int16_t>(bus_read_u16(window + 174)) * 8;
        if (w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > 256 || y + h > 192)
            continue;
        // Inside one panel (the commands in the tall one) it is that panel's.
        bool inside = false;
        for (int p = 0; p < hud.panels && !inside; ++p)
            inside = y >= hud.panel_y[p] &&
                     y + h <= hud.panel_y[p] + hud.panel_h[p];
        if (!hud.windows) {
            hud.win_x0 = x;
            hud.win_y0 = y;
            hud.win_x1 = x + w;
            hud.win_y1 = y + h;
        } else {
            hud.win_x0 = std::min(hud.win_x0, x);
            hud.win_y0 = std::min(hud.win_y0, y);
            hud.win_x1 = std::max(hud.win_x1, x + w);
            hud.win_y1 = std::max(hud.win_y1, y + h);
        }
        hud.windows = true;
        hud.across = hud.across || !inside;
        rects[opened++] = {x, y, x + w, y + h, !inside};
        if (x < kResultsMaxX) {
            hud.res_x0 = hud.results ? std::min(hud.res_x0, x) : x;
            hud.res_y0 = hud.results ? std::min(hud.res_y0, y) : y;
            hud.res_x1 = hud.results ? std::max(hud.res_x1, x + w) : x + w;
            hud.res_y1 = hud.results ? std::max(hud.res_y1, y + h) : y + h;
            hud.results = true;
        }
    }
    if (hud.across) {
        // Its windows reach as far right as the across ones (the spells' or
        // items' list starts left of the description, the items' at 112);
        // the commands window under them stops short (at 136 or 208).
        int right = 0;
        for (int i = 0; i < opened; ++i)
            if (rects[i].across) right = std::max(right, rects[i].x1);
        bool first = true;
        bool taken[7]{};
        const auto take = [&](int i) {
            const Rect& r = rects[i];
            hud.sub_x0 = first ? r.x0 : std::min(hud.sub_x0, r.x0);
            hud.sub_y0 = first ? r.y0 : std::min(hud.sub_y0, r.y0);
            hud.sub_x1 = first ? r.x1 : std::max(hud.sub_x1, r.x1);
            hud.sub_y1 = first ? r.y1 : std::max(hud.sub_y1, r.y1);
            first = false;
            taken[i] = true;
            int* out = hud.sub_rect[hud.subs++];
            out[0] = r.x0;
            out[1] = r.y0;
            out[2] = r.x1;
            out[3] = r.y1;
        };
        for (int i = 0; i < opened; ++i)
            if (rects[i].x1 >= right - 8) take(i);
        // A window opened over them from the left (not enough MP...) goes
        // with them, whole; the commands window, which they cover only up
        // to 8 pixels, stays with its panel. So does any window within the
        // chooser's rows whose rest is over one of them (the wider commands
        // window, 72 to 208): the panel and that one stand side by side and
        // show it whole, and cutting the panel at its left would lose the
        // panel's frame and green above and below it.
        const int listed = hud.subs;
        const auto with_panel = [&](const Rect& r) {
            bool chooser = false;
            for (int p = 0; p < hud.panels && !chooser; ++p)
                chooser = hud.panel_tall[p] && r.y0 >= hud.panel_y[p] &&
                          r.y1 <= hud.panel_y[p] + hud.panel_h[p];
            if (!chooser) return false;
            for (int s = 0; s < listed; ++s) {
                const int* o = hud.sub_rect[s];
                if (r.y0 >= o[1] && r.y1 <= o[3] && r.x1 <= o[2]) return true;
            }
            return false;
        };
        for (int i = 0; i < opened; ++i) {
            if (taken[i] || with_panel(rects[i])) continue;
            const Rect& r = rects[i];
            for (int s = 0; s < listed; ++s) {
                const int* o = hud.sub_rect[s];
                if (r.x0 < o[0] && r.x1 > o[0] + 8 && r.y0 < o[3] &&
                    r.y1 > o[1]) {
                    take(i);
                    break;
                }
            }
        }
    }
    hud.valid = hud.panels > 0 || hud.windows;
    return hud;
}

// Display > 2nd screen size sizes the inset over the main screen too: its
// default (30%) gives the sizes below, the others scale them.
constexpr int kDefaultSecondScreenSize = 30;

float SecondScreenFactor() {
    return float(nds_title_second_screen_size()) / kDefaultSecondScreenSize;
}

// A percent of the main screen at the default size, at the chosen one.
int OverPercent(int percent) {
    const long scaled = std::lround(percent * SecondScreenFactor());
    return int(std::clamp<long>(scaled, 1, 100));
}

// Pieces in the main screen's pixels: half size at the default 2nd screen
// size, from its bottom left (of a widened or taller view too), a 2-pixel gap
// under and beside each.
constexpr float kHalf = 0.5f;
constexpr float kGap = 2.0f;
constexpr float kLeft = 2.0f;
// A submenu starting left of this covers the panels' names: kept whole with
// them.
constexpr int kMinSubmenuX = 64;

// A main screen taller than wide: no room for two columns side by side.
bool PortraitView() {
    return nds_title_wide_height() > nds_title_wide_width();
}

// The pieces' scale, never past the DS's size. Portrait: the whole commands
// screen, sized by Display > 2nd screen size up to the main screen's width.
// Landscape: half size whatever that setting says, but never so big that the
// two columns of whole (256-wide) panels overlap.
float PieceScale() {
    const float width = float(nds_title_wide_width());
    if (PortraitView())
        return std::min({kHalf * SecondScreenFactor(),
                         (width - 2 * kLeft) / 256, 1.0f});
    return std::min({kHalf, (width - 2 * kLeft - kGap) / (2 * 256), 1.0f});
}

int CutBattleHud(const BattleHud& hud, NdsTitleInsetPiece* pieces) {
    int n = 0;
    const float half = PieceScale();
    const auto add = [&](float sx, float sy, float sw, float sh, float dx,
                         float dy, float scale) {
        if (n < kNdsTitleMaxInsetPieces)
            pieces[n++] = {sx, sy, sw, sh, dx, dy, sw * scale, sh * scale};
    };
    // Portrait: the commands screen whole, as on the DS (the panels one
    // above the other, the submenus and results where they open), at the
    // bottom in the middle.
    if (PortraitView()) {
        add(0, 0, 256, 192, (nds_title_wide_width() - 256 * half) / 2,
            float(nds_title_wide_height()) - 192 * half - kGap, half);
        return n;
    }
    // The results: big, at the top in the middle, at the UI size like the
    // main screen's text boxes.
    const auto results = [&](int wx0, int wy0, int wx1, int wy1) {
        const float x0 = float(std::max(wx0 - 3, 0));
        const float y0 = float(std::max(wy0 - 3, 0));
        const float w = float(std::min(wx1 + 3, 256)) - x0;
        const float h = float(std::min(wy1 + 3, 192)) - y0;
        const float scale = std::min({1.0f, 200.0f / w, 110.0f / h}) *
                            float(dq9::UiScale());
        add(x0, y0, w, h, (nds_title_wide_width() - w * scale) / 2, 6,
            scale);
        return n;
    };
    if (hud.panels == 0)
        return results(hud.win_x0, hud.win_y0, hud.win_x1, hud.win_y1);
    if (!hud.tall && hud.results)
        return results(hud.res_x0, hud.res_y0, hud.res_x1, hud.res_y1);
    // A party of one stands a panel higher, easier to see.
    const float raise = hud.panels == 1 ? 40 * half + kGap : 0.0f;
    // A submenu opens only while someone chooses commands. During the
    // actions the last chooser's windows stay open without showing: left
    // out, the panels split as usual.
    const bool submenu = hud.across && hud.tall && hud.sub_x0 >= kMinSubmenuX;
    if (hud.across && hud.tall && !submenu) {
        // A window across the panels that is not a submenu, or covers their
        // names too: all of it in one piece, so its windows stay whole, at
        // the bottom in the middle as the chooser's panel.
        int top = hud.panel_y[0], bottom = hud.panel_y[0] + hud.panel_h[0];
        for (int i = 1; i < hud.panels; ++i) {
            top = std::min(top, hud.panel_y[i]);
            bottom = std::max(bottom, hud.panel_y[i] + hud.panel_h[i]);
        }
        top = std::min(top, hud.win_y0);
        bottom = std::max(bottom, hud.win_y1);
        const float h = float(bottom - top);
        add(0, float(top), 256, h, (nds_title_wide_width() - 256 * half) / 2,
            float(nds_title_wide_height()) - h * half - kGap - raise, half);
        return n;
    }
    // While someone chooses commands, the chooser's panel stands at the
    // bottom in the middle, with the windows it opens (spells, items, the
    // target) as they stand beside it on the DS, so the eyes stay there.
    // The others' panels go in one column on the Battle stats pos. side, or in
    // two columns, one in each bottom corner (Center, or a submenu open), the
    // party's order down the left column then the right, each column standing
    // on the bottom edge; they keep only their name and HP/MP (and their right
    // edge), what a submenu beside them leaves.
    int chooser = -1;
    if (hud.tall)
        for (int i = 0; i < hud.panels && chooser < 0; ++i)
            if (hud.panel_tall[i]) chooser = i;
    // How much of a panel is shown: up to the submenu's windows beside it
    // (the items' list reaches further left than its description).
    const auto panel_w = [&](int i) {
        if (!submenu) return i == chooser ? 256 : 119 + 15;
        int cut = 256;
        for (int s = 0; s < hud.subs; ++s)
            if (hud.sub_rect[s][1] < hud.panel_y[i] + hud.panel_h[i] &&
                hud.sub_rect[s][3] > hud.panel_y[i])
                cut = std::min(cut, hud.sub_rect[s][0]);
        return i == chooser ? cut : std::min(cut, 119);
    };
    int others[4]{};
    int count = 0;
    for (int i = 0; i < hud.panels; ++i)
        if (i != chooser) others[count++] = i;
    // Battle stats pos. at Left or Right: all the panels in one column on that
    // side, while the actions play and while commands are chosen alike. Center
    // keeps the two columns. A submenu open beside them keeps the two columns.
    const int stats = nds_title_setting_value(kBattleStatsPosId);
    const bool one_column = !submenu && stats != kStatsCenter;
    const int per_column = one_column ? 4 : 2;
    for (int column = 0; column * per_column < count; ++column) {
        const int first = column * per_column;
        const int last = std::min(first + per_column, count);
        float total = raise;
        int widest = 0;
        for (int k = first; k < last; ++k) {
            total += hud.panel_h[others[k]] * half + kGap;
            widest = std::max(widest, panel_w(others[k]));
        }
        float y = float(nds_title_wide_height()) - total;
        const bool left = one_column ? stats == kStatsLeft : column == 0;
        const float dx = left
            ? kLeft
            : float(nds_title_wide_width()) - kLeft - widest * half;
        for (int k = first; k < last; ++k) {
            const int i = others[k];
            const float sx = float(hud.panel_x[i]);
            const float sy = float(hud.panel_y[i]);
            const float sh = float(hud.panel_h[i]);
            // Whole rows: OutsideFrames leaves only what is inside the frames.
            if (submenu) {
                add(sx, sy, float(panel_w(i)), sh, dx, y, half);
            } else {
                // Each panel's name and HP/MP, then its right edge.
                add(sx, sy, 119, sh, dx, y, half);
                add(sx + 241, sy, 15, sh, dx + 119 * half, y, half);
            }
            y += sh * half + kGap;
        }
    }
    if (chooser >= 0) {
        // The chooser's panel and the submenu's windows, window by window, as
        // they stand together: what is between them and their bounds (the
        // other panels' edges) stays out.
        const int px = hud.panel_x[chooser];
        const int py = hud.panel_y[chooser];
        const int pw = panel_w(chooser);
        const int ph = hud.panel_h[chooser];
        int x0 = px, y0 = py, x1 = px + pw, y1 = py + ph;
        if (submenu) {
            x0 = std::min(x0, hud.sub_x0);
            y0 = std::min(y0, hud.sub_y0);
            x1 = std::max(x1, hud.sub_x1);
            y1 = std::max(y1, hud.sub_y1);
        }
        const float x = (nds_title_wide_width() - (x1 - x0) * half) / 2;
        const float top =
            float(nds_title_wide_height()) - (y1 - y0) * half - kGap - raise;
        add(float(px), float(py), float(pw), float(ph),
            x + (px - x0) * half, top + (py - y0) * half, half);
        if (submenu)
            for (int s = 0; s < hud.subs; ++s) {
                const int* r = hud.sub_rect[s];
                add(float(r[0]), float(r[1]), float(r[2] - r[0]),
                    float(r[3] - r[1]), x + (r[0] - x0) * half,
                    top + (r[1] - y0) * half, half);
            }
    }
    return n;
}

// The ending's staff roll routes the 3D to the top LCD as a battle does, with
// the credits scrolling on the bottom one over black, and no battle panels.
// A second screen that is mostly black there is drawn over the whole main
// screen instead, as big as fits in the middle, the black left out and
// the letters solid. (A battle's commands screen, the wood, is not black;
// a faded one is left out whole either way.)
bool MostlyBlack(const uint32_t* pixels, int width) {
    constexpr uint32_t kDark = 24;
    const size_t count = size_t(width) * 192;
    size_t black = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t rgb = pixels[i];
        if (std::max({rgb >> 16 & 0xFFu, rgb >> 8 & 0xFFu, rgb & 0xFFu}) <=
            kDark)
            ++black;
    }
    return black * 10 >= count * 7;
}

int OverTheView(const uint32_t* pixels, int width, uint32_t* out,
                NdsTitleInsetPiece* pieces) {
    const size_t count = size_t(width) * 192;
    const auto high = [&](size_t i) {
        const uint32_t rgb = pixels[i];
        return std::max({rgb >> 16 & 0xFFu, rgb >> 8 & 0xFFu, rgb & 0xFFu});
    };
    for (size_t i = 0; i < count; ++i) {
        const uint32_t alpha = std::min<uint32_t>(255, high(i) * 3);
        out[i] = alpha << 24 | (pixels[i] & 0xFFFFFFu);
    }
    // Over the bright 3D the letters need an edge: the black within one
    // pixel of one is kept, dark and mostly solid.
    constexpr uint32_t kLetter = 85;
    constexpr uint32_t kOutline = 0xD0000000u;
    constexpr int kReach = 1;
    for (int y = 0; y < 192; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            if ((out[i] >> 24) >= (kOutline >> 24)) continue;
            bool near = false;
            for (int dy = -kReach; dy <= kReach && !near; ++dy) {
                const int ny = y + dy;
                if (ny < 0 || ny >= 192) continue;
                for (int dx = -kReach; dx <= kReach && !near; ++dx) {
                    const int nx = x + dx;
                    if (nx < 0 || nx >= width) continue;
                    near = high(size_t(ny) * width + nx) >= kLetter;
                }
            }
            if (near) out[i] = kOutline;
        }
    }
    // As big as fits: the full height, or in a portrait view the full width.
    const float view_w = float(nds_title_wide_width());
    const float view_h = float(nds_title_wide_height());
    const float scale = std::min(view_h / 192, view_w / float(width));
    const float w = float(width) * scale, h = 192 * scale;
    pieces[0] = {0, 0, float(width), 192, (view_w - w) / 2,
                 (view_h - h) / 2, w, h};
    return 1;
}

// Whether a window's white frame is on screen along its top, between x0 and
// x1 from y0: one of its first rows white nearly all the way. A window the
// game is done with can stay flagged open without being drawn (the co-op
// de grace's confirmation, at 40,40 and 40,128, through the actions and
// past the battle's end); its top then crosses the panels, whose boxes the
// panels' coloured background keeps apart.
bool FrameDrawn(const uint32_t* pixels, int width, int x0, int y0, int x1) {
    const int from = std::max(x0 + 8, 0), to = std::min(x1 - 8, width);
    if (to - from < 16) return true;
    for (int y = std::max(y0, 0); y < std::min(y0 + 8, 192); ++y) {
        int white = 0;
        for (int x = from; x < to; ++x)
            white += FramePixel(pixels[size_t(y) * width + x]) ? 1 : 0;
        if (white * 10 >= (to - from) * 9) return true;
    }
    return false;
}

// The map over the field, as last presented: its size (percent of the DS
// screen) and when, in ms. The frontend stops asking for it when the second
// screen is hidden or elsewhere, so an old one means none.
std::atomic<int> g_map_percent{0};
std::atomic<int64_t> g_map_shown_ms{0};

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// screen: the LCD the inset shows. The field puts the 3D on the bottom LCD,
// so its inset is the top one; the battle the other way round.
int InsetOverlay(int screen, const uint32_t* pixels, int width,
                 uint32_t* out, NdsTitleInsetPiece* pieces,
                 int* piece_count) {
    if (nds_title_setting_value(kSecondScreenOverId) != kOver ||
        !g_over_at_swap.load(std::memory_order_relaxed))
        return 0;
    if (screen == 0) {
        const uint32_t shown = MapShown();
        if (shown == 0) {
            // Still over the main screen, which keeps its size, but as one
            // empty piece: nothing drawn, and no touches taken.
            pieces[0] = {};
            *piece_count = 1;
            return 100;
        }
        SeeThrough(pixels, width, out, Fill(kMapOpacityId));
        ApplyShown(out, width, shown);
        const int percent = OverPercent(kMapPercent);
        g_map_percent.store(percent, std::memory_order_relaxed);
        g_map_shown_ms.store(NowMs(), std::memory_order_relaxed);
        return percent;
    }
    if (!g_battle_at_swap.load(std::memory_order_relaxed)) return 0;
    BattleHud hud;
    {
        std::lock_guard<std::mutex> lock(g_hud_mutex);
        hud = g_hud;
    }
    if (!hud.valid && MostlyBlack(pixels, width)) {
        *piece_count = OverTheView(pixels, width, out, pieces);
        return 100;
    }
    if (hud.results &&
        !FrameDrawn(pixels, width, hud.res_x0, hud.res_y0, hud.res_x1))
        hud.results = false;
    // The results (experience, gold, items) shown on their own at the top
    // stay see-through over the 3D whatever Battle opacity says.
    const bool results_only = hud.valid && !PortraitView() &&
                              (hud.panels == 0 || (!hud.tall && hud.results));
    SeeThrough(pixels, width, out,
               results_only ? kResultsFill : Fill(kBattleOpacityId));
    OutsideFrames(pixels, width, out);
    ApplyShown(out, width, HudShown());
    // Until the panels are up, the whole screen (sized by the setting in
    // portrait only, as the pieces are).
    if (!hud.valid)
        return PortraitView() ? OverPercent(kBattlePercent) : kBattlePercent;
    *piece_count = CutBattleHud(hud, pieces);
    return 100;
}

// Called once per presented frame on the frontend thread.
bool Wide() {
    return nds_title_setting_value(kSecondScreenOverId) == kOver &&
           g_wide_at_swap.load(std::memory_order_relaxed) &&
           !dq9::MoviePlaying();
}

// Called once per presented frame on the frontend thread.
int InsetCorner() {
    return g_battle_at_swap.load(std::memory_order_relaxed)
        ? 0 : nds_title_setting_value(kMapCornerId);
}

const bool kRegistered = (nds_title_set_stacked_layout_query(Wanted),
                          nds_title_set_wide_query(Wide),
                          nds_title_set_stacked_gap_query(StackedGap),
                          nds_title_set_inset_below_query(InsetBelow),
                          nds_title_set_inset_overlay_query(InsetOverlay),
                          nds_title_set_inset_corner_query(InsetCorner),
                          nds_title_set_main_screen_query(MainScreen),
                          true);

}  // namespace

// After 0x021A1E24, in the draw of the field's monsters (ov017 0x021A1D98):
// r9 is how many of the area's 12 it draws, nearest first, 7 less the
// characters there. All of them in a view larger than the DS's; the box test
// still skips those out of it.
NDS_TITLE_HOOK void Dq9WideMonsterCount(uint32_t* r9) {
    constexpr uint32_t kAreaMonsters = 12;
    if (nds_title_wide_width() > 256 || nds_title_wide_height() > 192)
        *r9 = kAreaMonsters;
}

namespace dq9 {

// The same rect as the frontend's (frontend_window_size.h,
// nds_single_layout): in a corner of the view, two pixels off its edges.
bool FieldMapRect(double* x0, double* y0, double* x1, double* y1) {
    constexpr int64_t kStaleMs = 500;
    if (g_battle_at_swap.load(std::memory_order_relaxed) ||
        !g_over_at_swap.load(std::memory_order_relaxed) ||
        nds_title_setting_value(kSecondScreenOverId) != kOver ||
        MapHidden() ||
        NowMs() - g_map_shown_ms.load(std::memory_order_relaxed) > kStaleMs)
        return false;
    const int percent = g_map_percent.load(std::memory_order_relaxed);
    const int view_w = nds_title_wide_width();
    const int view_h = nds_title_wide_height();
    const double w = 256.0 * percent / 100, h = 192.0 * percent / 100;
    const double margin = percent < 100 ? 2.0 : 0.0;
    const int corner = nds_title_setting_value(kMapCornerId);
    *x0 = (corner & 1 ? view_w - w - margin : margin) - (view_w - 256) / 2;
    *y0 = (corner & 2 ? margin : view_h - h - margin) - (view_h - 192) / 2;
    *x1 = *x0 + w;
    *y1 = *y0 + h;
    return true;
}

void ToggleFieldMap() {
    if (nds_title_setting_value(kSecondScreenOverId) != kOver) return;
    g_map_hidden.store(!g_map_hidden.load(std::memory_order_relaxed),
                       std::memory_order_relaxed);
}

void SampleScreenLayout() {
    g_title_at_swap.store(TitleScreen(), std::memory_order_relaxed);
    const bool battle = InBattle();
    constexpr int kKrakPotOverlay = 6, kRecordsOverlay = 8;
    const bool krak_pot = battle && LoadedOverlay(0) == kKrakPotOverlay &&
                          LoadedOverlay(1) != kRecordsOverlay;
    const bool skill_points = battle && BattleSkillPoints();
    const bool touch_main = krak_pot || skill_points || AttributesPage();
    static int touch_changed_swaps = 0;
    if (touch_main == g_touch_main_at_swap.load(std::memory_order_relaxed)) {
        touch_changed_swaps = 0;
    } else if (++touch_changed_swaps >= kTouchMainSettleSwaps) {
        touch_changed_swaps = 0;
        g_touch_main_at_swap.store(touch_main, std::memory_order_relaxed);
    }
    g_battle_at_swap.store(battle, std::memory_order_relaxed);
    const bool running = GameModeRunning();
    // The records pages and the Krak Pot also route engine A to the top LCD,
    // so they pass for a battle: they stay pages all the same (4:3, no
    // second screen over them). So does the skill points screen after a
    // level-up, which would put its menu over the skills list, and the
    // accolade screen, which would put it over the message box.
    const bool page = FullScreenPage() || skill_points ||
                      (battle && BattleAccolade());
    g_over_at_swap.store(running && !page, std::memory_order_relaxed);
    const bool wide = running && !page && (battle || FieldLoaded());
    static int changed_swaps = 0;
    if (wide == g_wide_at_swap.load(std::memory_order_relaxed)) {
        changed_swaps = 0;
    } else if (++changed_swaps >= kWideSettleSwaps) {
        changed_swaps = 0;
        g_wide_at_swap.store(wide, std::memory_order_relaxed);
    }
    const bool field_map = running && !page && ShowsFieldMap();
    static int map_changed_swaps = 0;
    if (field_map == g_field_map_at_swap.load(std::memory_order_relaxed)) {
        map_changed_swaps = 0;
    } else if (++map_changed_swaps >= kFieldMapSettleSwaps) {
        map_changed_swaps = 0;
        g_field_map_at_swap.store(field_map, std::memory_order_relaxed);
    }
    const BattleHud hud = battle ? ReadBattleHud() : BattleHud{};
    const bool boss_levelling = LegacyBossLevelling();
    g_hide_hud_at_swap.store(battle && (boss_levelling || OpeningMessage() ||
                                        (!hud.tall && ShowcaseActionPlaying())),
                             std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(g_hud_mutex);
    g_hud = hud;
}

}  // namespace dq9
