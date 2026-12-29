// Battle Records gets a "Sound Test" row, before First Completion Records (the
// last of its menu when it is there, else ours is), which opens a
// page that plays the game's music, jingles and effects by number. See
// config/hooks/dq9_arm9_ov008.toml for the guest code.
//
// The menu's rows are buttons, sprites with their text drawn in (one file per
// language, data/ani/cell_jrm.gp2). The file has a ninth one the game never
// shows, "DUMMY": our row is entry code 8, that button, with the text drawn
// over in the buttons' own font (s7, or their narrow letters).
//
// The page is the same menu with other entries: the first buttons, their text
// replaced by a name and a number, and put back when the page closes. The
// cursor, the pen and the mouse work as in the menu. Left and right change
// the number, faster the longer they are held (the pen on an arrow too), L and
// R by 10 or 100, A plays or stops, B goes back.
//
// The menu's entry codes are 8 bytes at scene + 0x744 with their count right
// after. With all of the game's entries First Completion Records is the ninth:
// it has no byte, and reading it gives the count, 9. The hooks after the reads
// make that its code, 7.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "io.h"
#include "lang.h"
#include "sound_effects.h"
#include "sound_player.h"
#include "title_hooks.h"

namespace {

using sound_player::Call;
using sound_player::Calls;

// ---- Guest layout -------------------------------------------------------

constexpr uint32_t kSceneSprites = 0x730u;  // -> the sprite set
constexpr uint32_t kSceneCells = 0x734u;    // -> its cells, 40 bytes each
constexpr uint32_t kSceneEntries = 0x744u;  // u8[8] codes, 0xFF = none
constexpr uint32_t kSceneCount = 0x74Cu;    // u8
constexpr uint32_t kSceneList = 0x750u;     // the cursor's widget
constexpr uint32_t kSceneFlags = 0xB18u;    // u32
constexpr uint32_t kFlagScrolls = 0x10u;    // more rows than the screen shows
constexpr uint32_t kSceneStartCode = 0xB28u;  // u8: the cursor starts there
constexpr uint32_t kSceneFirst = 0xB29u;      // u8: first entry shown

constexpr uint32_t kSlots = 8u;
constexpr uint32_t kOurCode = 8u;  // the DUMMY button
constexpr uint32_t kLastCode = 7u;  // First Completion Records
constexpr uint32_t kNinth = 9u;     // what it reads as when it is the ninth

constexpr uint32_t kSpritesMapping = 56u;  // u32: tile step 32 << this
constexpr uint32_t kSpritesBase = 68u;     // u32: byte offset in VRAM
constexpr uint32_t kSpritesSub = 80u;      // u8: 0 main engine, 1 sub
constexpr uint32_t kCellSize = 40u;        // +0 u16 sprites, +4 -> 6 bytes each

constexpr uint32_t kPad = 0x02114E30u;    // u16 held, u16 held a frame ago
constexpr uint32_t kTouch = 0x02114E54u;  // read as 0x02012A94 does
constexpr uint32_t kKeysChoose = 0x401u;  // A, X
constexpr uint32_t kKeysBack = 0x806u;    // B, Y, Select
constexpr uint32_t kKeyRight = 0x010u, kKeyLeft = 0x020u;
constexpr uint32_t kKeyR = 0x100u, kKeyL = 0x200u;

constexpr uint32_t kFnSession = 0x0202AE28u;      // -> the wireless session
constexpr uint32_t kFnInSession = 0x0202C550u;    // (session): multiplayer
constexpr uint32_t kFnEffect = 0x0205EAB0u;       // (effects, index, handle)
constexpr uint32_t kEffects = 0x02108760u;
constexpr uint32_t kEffectChoose = 1u;
constexpr uint32_t kFnListReset = 0x02186964u;    // (scene): cursor and rows
constexpr uint32_t kFnListEntries = 0x02186CECu;  // (scene): the game's codes
constexpr uint32_t kInputReturn = 0x0218618Cu;    // the hooked instruction

constexpr uint32_t kFontIndex = 0x0210782Cu;   // the s7 font's glyphs
constexpr uint32_t kFontBitmap = 0x02107834u;  // and its strip
constexpr int kFontRows = 12;

// ---- The tracks ---------------------------------------------------------

// Sequence numbers of bgm.sdat, and its three streams (154 to 156).
constexpr uint8_t kMusic[] = {
    1,  2,  3,  4,  5,  6,  7,  8,  10, 11, 12, 13, 14, 15, 16, 17,
    18, 19, 20, 21, 22, 23, 24, 26, 27, 28, 29, 30, 31, 32, 33, 34,
    35, 36, 37, 38, 40, 41, 43, 44, 45, 46, 47, 80, 81, 154, 155, 156,
};
constexpr uint8_t kJingles[] = {
    50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68,
};

template <size_t N>
constexpr int EffectCount(const EffectRun (&runs)[N]) {
    int count = 0;
    for (const EffectRun& run : runs) count += run.count;
    return count;
}

struct Effect {
    int archive, index;
};
Effect EffectAt(const EffectRun* run, int number) {
    while (number >= run->count) number -= (run++)->count;
    return {run->archive, run->first + number};
}

struct Row {
    const char* text;  // key in res/lang [sound_test]
    int count;
    int step;        // what L and R move by
    int left_arrow;  // from the button's right end
};
enum { kRowMusic, kRowJingles, kRowField, kRowBattle };
constexpr Row kRows[] = {
    {"music", static_cast<int>(std::size(kMusic)), 10, 60},
    {"jingles", static_cast<int>(std::size(kJingles)), 10, 60},
    {"field_effects", EffectCount(kFieldEffects), 100, 64},
    {"battle_effects", EffectCount(kBattleEffects), 100, 64},
};
constexpr int kRowCount = static_cast<int>(std::size(kRows));

// ---- State --------------------------------------------------------------

struct Button {
    std::string text;            // what is drawn on it ("" = the game's)
    std::vector<uint16_t> shown;  // its pixels as we left them
    std::vector<uint16_t> game;   // and as the game had them (page rows)
};

// An arrow being held, on the page or on the pad.
struct Hold {
    int side = 0;  // -1 left, 1 right, 0 none
    int row = 0;
    bool pen = false;
    uint64_t last = 0;     // vblank of the last look
    double seconds = 0;    // since it went down
    double progress = 0;   // part of a number still to turn
};

struct State {
    bool open = false;
    bool busy = false;  // guest calls under way
    bool skip = false;  // the menu's own choice code is skipped this frame
    Calls calls;
    int number[kRowCount] = {};
    Hold hold;
    uint8_t start_code = 0;
    std::array<Button, kOurCode + 1> buttons;
};

State g;

// ---- Drawing on a button ------------------------------------------------

constexpr int kButtonWidth = 136, kButtonHeight = 16;
// Colours of the buttons' palettes: the text and its outline.
constexpr uint8_t kInk = 15, kOutline = 14;

// One sprite of a button: where it goes and its first tile.
struct Piece {
    int x, y, w, h;
    uint32_t tiles;
};

std::vector<Piece> Pieces(uint32_t scene, uint32_t code) {
    static constexpr int kSizes[3][4][2] = {
        {{8, 8}, {16, 16}, {32, 32}, {64, 64}},
        {{16, 8}, {32, 8}, {32, 16}, {64, 32}},
        {{8, 16}, {8, 32}, {16, 32}, {32, 64}},
    };
    std::vector<Piece> out;
    const uint32_t sprites = bus_read_u32(scene + kSceneSprites);
    const uint32_t cells = bus_read_u32(scene + kSceneCells);
    if (!sprites || !cells) return out;
    const uint32_t vram =
        (bus_read_u8(sprites + kSpritesSub) ? 0x06600000u : 0x06400000u) +
        bus_read_u32(sprites + kSpritesBase);
    const uint32_t step = 32u << (bus_read_u32(sprites + kSpritesMapping) & 3u);
    const uint32_t cell = cells + kCellSize * code;
    const uint32_t count = bus_read_u16(cell);
    const uint32_t attributes = bus_read_u32(cell + 4u);
    if (!attributes || count > 16u) return out;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t a0 = bus_read_u16(attributes + 6u * i);
        const uint32_t a1 = bus_read_u16(attributes + 6u * i + 2u);
        const uint32_t a2 = bus_read_u16(attributes + 6u * i + 4u);
        if (a0 >> 14 > 2u) continue;
        const int* size = kSizes[a0 >> 14][a1 >> 14];
        out.push_back({static_cast<int>(a1 & 0x1FFu), static_cast<int>(a0 & 0xFFu),
                       size[0], size[1], vram + (a2 & 0x3FFu) * step});
    }
    return out;
}

std::vector<uint16_t> ReadTiles(const std::vector<Piece>& pieces) {
    std::vector<uint16_t> out;
    for (const Piece& p : pieces)
        for (int i = 0; i < p.w * p.h / 2; i += 2)
            out.push_back(bus_read_u16(p.tiles + static_cast<uint32_t>(i)));
    return out;
}

void WriteTiles(const std::vector<Piece>& pieces, const std::vector<uint16_t>& data) {
    size_t at = 0;
    for (const Piece& p : pieces)
        for (int i = 0; i < p.w * p.h / 2 && at < data.size(); i += 2)
            bus_write_u16(p.tiles + static_cast<uint32_t>(i), data[at++]);
}

using Pixels = std::array<std::array<uint8_t, kButtonWidth>, kButtonHeight>;

// Copies between the tiles' data (4 bits a pixel) and the button's picture.
void Convert(const std::vector<Piece>& pieces, std::vector<uint16_t>* data,
             Pixels* pixels, bool to_pixels) {
    size_t base = 0;
    for (const Piece& p : pieces) {
        for (int y = 0; y < p.h; ++y) {
            for (int x = 0; x < p.w; ++x) {
                const int px = p.x + x, py = p.y + y;
                if (px >= kButtonWidth || py >= kButtonHeight) continue;
                const size_t tile = static_cast<size_t>((y / 8) * (p.w / 8) + x / 8);
                uint16_t& word = (*data)[base + 16u * tile +
                                         static_cast<size_t>(2 * (y % 8) + x % 8 / 4)];
                const int shift = 4 * (x % 4);
                uint8_t& pixel = (*pixels)[static_cast<size_t>(py)][static_cast<size_t>(px)];
                if (to_pixels)
                    pixel = static_cast<uint8_t>(word >> shift & 15);
                else
                    word = static_cast<uint16_t>((word & ~(15 << shift)) | pixel << shift);
            }
        }
        base += static_cast<size_t>(p.w * p.h / 4);
    }
}

// A glyph: its width, and its pixels by row of the button from kGlyphTop.
constexpr int kGlyphTop = 2;
struct Glyph {
    size_t length = 0;  // bytes of text it stands for
    int width = 0;
    std::array<uint32_t, kFontRows> rows{};  // bit c = column c
};

// The glyph of the s7 font at the start of `text`, found as 0x020424F4 finds
// it. Length 0 when there is none.
Glyph FontGlyph(std::string_view text) {
    Glyph out;
    const uint32_t index = bus_read_u32(kFontIndex);
    const uint32_t bitmap = bus_read_u32(kFontBitmap);
    if (!index || !bitmap) return out;
    const uint32_t count = bus_read_u32(index + 4u);
    const uint32_t entries = bus_read_u32(index + 16u);
    const uint32_t stride = bus_read_u16(bitmap + 4u) / 8u;
    const uint32_t strip = bus_read_u32(bitmap + 12u);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = entries + 8u * i;
        const uint32_t sequence = bus_read_u32(entry);
        const uint32_t n = bus_read_u8(entry + 5u) & 0x3Fu;
        if (n == 0 || n > text.size()) continue;
        uint32_t k = 0;
        while (k < n && bus_read_u8(sequence + k) == static_cast<uint8_t>(text[k])) ++k;
        if (k < n) continue;
        out.length = n;
        out.width = static_cast<int8_t>(bus_read_u8(entry + 4u));
        const uint32_t column = bus_read_u16(entry + 6u);
        for (uint32_t row = 0; row < static_cast<uint32_t>(kFontRows); ++row)
            for (int c = 0; c < out.width; ++c) {
                const uint32_t bit = column + static_cast<uint32_t>(c);
                if (bus_read_u8(strip + row * stride + bit / 8u) >> (7u - bit % 8u) & 1u)
                    out.rows[row] |= 1u << c;
            }
        return out;
    }
    return out;
}

// The Italian and Spanish buttons are lettered narrower than any font of the
// game: the letters our texts need, after those buttons. Rows from `top`.
struct NarrowGlyph {
    const char* text;
    int top;
    const char* rows;
};
constexpr NarrowGlyph kNarrow[] = {
    {"F", 5, "### #.. ##. #.. #.. #.."},
    {"J", 5, "..# ..# ..# ..# #.# .#."},
    {"M", 5, "#...# ##.## #.#.# #.#.# #...# #...#"},
    {"P", 5, "##. #.# #.# ##. #.. #.."},
    {"S", 5, ".## #.. .#. ..# ..# ##."},
    {"T", 5, "### .#. .#. .#. .#. .#."},
    {"X", 5, "#.# #.# .#. .#. #.# #.#"},
    {"a", 6, "##. ..# .## #.# .##"},
    {"b", 5, "#.. ##. #.# #.# #.# ##."},
    {"c", 6, ".# #. #. #. .#"},
    {"d", 5, "..# .## #.# #.# #.# .##"},
    {"e", 6, ".#. #.# ### #.. .##"},
    {"g", 6, ".## #.# #.# .## ..# ##."},
    {"i", 5, "# . # # # #"},
    {"l", 5, "# # # # # #"},
    {"m", 6, "##.#. #.#.# #.#.# #.#.# #.#.#"},
    {"n", 6, "##. #.# #.# #.# #.#"},
    {"o", 6, ".#. #.# #.# #.# .#."},
    {"p", 6, "##. #.# #.# #.# ##. #.."},
    {"r", 6, "## #. #. #. #."},
    {"s", 6, ".## #.. ### ..# ##."},
    {"t", 5, "#. ## #. #. #. .#"},
    {"u", 6, "#.# #.# #.# #.# .##"},
    {"<'i>", 3, ".# #. .. #. #. #. #. #."},
    {"<'u>", 3, ".#. #.. ... #.# #.# #.# #.# .##"},
};

Glyph NarrowLetter(std::string_view text) {
    Glyph out;
    for (const NarrowGlyph& g : kNarrow) {
        const std::string_view name = g.text;
        if (text.substr(0, name.size()) != name) continue;
        out.length = name.size();
        size_t row = static_cast<size_t>(g.top - kGlyphTop);
        int column = 0;
        for (const char* p = g.rows; *p; ++p) {
            if (*p == ' ') {
                ++row;
                column = 0;
                continue;
            }
            if (*p == '#') out.rows[row] |= 1u << column;
            out.width = std::max(out.width, ++column);
        }
        break;
    }
    return out;
}

// Lays `text` out from `x`; draws it when `pixels` is given. Returns its width.
int Write(std::string_view text, int x, bool narrow, Pixels* pixels) {
    const int start = x;
    while (!text.empty()) {
        Glyph glyph;
        if (text[0] != ' ') {
            if (narrow) glyph = NarrowLetter(text);
            if (!glyph.length) glyph = FontGlyph(text);
        }
        if (!glyph.length) {  // a space, or nothing the font has
            x += narrow ? 2 : 3;
            text.remove_prefix(1);
            continue;
        }
        text.remove_prefix(glyph.length);
        for (int row = 0; pixels && row < kFontRows; ++row) {
            for (int c = 0; c < glyph.width; ++c) {
                if (!(glyph.rows[static_cast<size_t>(row)] >> c & 1u)) continue;
                const int px = x + c, py = row + kGlyphTop;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int ox = px + dx, oy = py + dy;
                        if (ox < 2 || ox >= kButtonWidth - 2 || oy < 2 || oy > 13) continue;
                        uint8_t& p = (*pixels)[static_cast<size_t>(oy)][static_cast<size_t>(ox)];
                        if (dx == 0 && dy == 0) p = kInk;
                        else if (p != kInk) p = kOutline;
                    }
                }
            }
        }
        x += glyph.width + 1;
    }
    return x > start ? x - start - 1 : 0;
}

// Where the buttons' text starts, by language (1 English .. 6 Japanese).
constexpr int kTextStart[] = {18, 13, 14, 8, 6, 10};

// The right arrow of a page's row, from the button's right end.
constexpr int kRightArrow = 13, kArrowWidth = 5;

// A button's right end: the Japanese ones are shorter.
int ButtonEnd(const Pixels& pixels) {
    int end = kButtonWidth;
    while (end > 0 && pixels[8][static_cast<size_t>(end - 1)] == 0) --end;
    return end;
}

int g_button_end = kButtonWidth;

// Puts `label` on the button of `code`, and `number` between arrows on its
// right, the left one `left_arrow` from the end, unless it is empty. Does nothing while the button still shows that.
void Paint(uint32_t scene, uint32_t code, const std::string& label,
           const std::string& number, int left_arrow) {
    const std::vector<Piece> pieces = Pieces(scene, code);
    if (pieces.empty()) return;
    std::vector<uint16_t> data = ReadTiles(pieces);
    Button& button = g.buttons[code];
    const std::string text = label + "\n" + number;
    if (button.text == text && button.shown == data) return;
    Pixels pixels{};
    Convert(pieces, &data, &pixels, true);
    const int end = ButtonEnd(pixels);
    if (end < 80) return;  // not loaded
    g_button_end = end;
    // The background has one colour per row; column 4 never has text.
    for (size_t y = 2; y < 14; ++y)
        for (int x = 5; x < end - 3; ++x) pixels[y][static_cast<size_t>(x)] = pixels[y][4];
    const uint32_t language = dq9::TextLanguage();
    const bool known = language >= 1u && language <= std::size(kTextStart);
    Write(label, kTextStart[known ? language - 1u : 0u],
          language == 4u || language == 5u, &pixels);
    if (!number.empty()) {
        Write("<l_a>", end - left_arrow, false, &pixels);
        Write("<r_a>", end - kRightArrow, false, &pixels);
        const int middle = end - (left_arrow + kRightArrow - kArrowWidth) / 2;
        Write(number, middle - Write(number, 0, false, nullptr) / 2, false, &pixels);
    }
    Convert(pieces, &data, &pixels, false);
    WriteTiles(pieces, data);
    button.text = text;
    button.shown = std::move(data);
}

// ---- The menu and the page ----------------------------------------------

const char* Text(const char* key) { return dq9::Tr("sound_test", key, dq9::TextLanguage()); }

uint32_t Count(uint32_t scene) { return bus_read_u8(scene + kSceneCount); }

bool IsOurs(uint32_t scene, int entry) {
    if (entry < 0 || static_cast<uint32_t>(entry) >= std::min(Count(scene), kSlots))
        return false;
    return bus_read_u8(scene + kSceneEntries + static_cast<uint32_t>(entry)) == kOurCode;
}

// Our entry, after the game's first seven at most.
void AddEntry(uint32_t scene) {
    // The menu is a new one unless the page is closing.
    if (!g.busy) g = State{};
    const uint32_t count = Count(scene);
    if (count >= kSlots) return;
    bus_write_u8(scene + kSceneEntries + count, static_cast<uint8_t>(kOurCode));
    bus_write_u8(scene + kSceneCount, static_cast<uint8_t>(count + 1u));
}

// The entry under the cursor, as 0x0205BB94 has it.
int Cursor(uint32_t scene) {
    const uint32_t w = scene + kSceneList;
    const uint32_t in_page = bus_read_u32(bus_read_u32(w + 44u)) +
                             bus_read_u32(bus_read_u32(w + 36u)) *
                                 bus_read_u32(bus_read_u32(w + 40u));
    return static_cast<int>(in_page + bus_read_u32(w + 8u) * bus_read_u32(w + 12u) *
                                          bus_read_u32(w + 20u));
}

void QueueChooseSound() {
    g.calls.push_back({kFnEffect, kEffects, kEffectChoose, 0, {}});
}

void OpenPage(uint32_t scene) {
    g.open = true;
    g.hold = {};
    sound_player::Enter();
    for (uint32_t i = 0; i < kSlots; ++i)
        bus_write_u8(scene + kSceneEntries + i,
                     static_cast<uint8_t>(i < static_cast<uint32_t>(kRowCount) ? i : 0xFFu));
    for (uint32_t i = 0; i < static_cast<uint32_t>(kRowCount); ++i)
        g.buttons[i].game = ReadTiles(Pieces(scene, i));
    bus_write_u8(scene + kSceneCount, static_cast<uint8_t>(kRowCount));
    bus_write_u8(scene + kSceneFirst, 0u);
    bus_write_u32(scene + kSceneFlags, bus_read_u32(scene + kSceneFlags) & ~kFlagScrolls);
    g.start_code = bus_read_u8(scene + kSceneStartCode);
    bus_write_u8(scene + kSceneStartCode, 0u);
    QueueChooseSound();
    g.calls.push_back({kFnListReset, scene, 0, 0, {}});
}

void ClosePage(uint32_t scene) {
    g.open = false;
    for (uint32_t i = 0; i < static_cast<uint32_t>(kRowCount); ++i) {
        WriteTiles(Pieces(scene, i), g.buttons[i].game);
        g.buttons[i] = Button{};
    }
    sound_player::Leave(&g.calls);
    QueueChooseSound();
    g.calls.push_back({kFnListEntries, scene, 0, 0, [scene](uint32_t) {
        // The cursor goes back on our row.
        bus_write_u8(scene + kSceneStartCode, static_cast<uint8_t>(kOurCode));
    }});
    g.calls.push_back({kFnListReset, scene, 0, 0, [scene](uint32_t) {
        bus_write_u8(scene + kSceneStartCode, g.start_code);
    }});
}

void Turn(int row, int by) {
    const int count = kRows[row].count;
    g.number[row] = ((g.number[row] + by) % count + count) % count;
}

void PlayOrStop(int row) {
    using namespace sound_player;
    const int number = g.number[row];
    if (row == kRowMusic) {
        if (MusicPlays(kMusic[number])) Stop(&g.calls);
        else PlayMusic(kMusic[number], &g.calls);
    } else if (row == kRowJingles) {
        if (JinglePlays(kJingles[number])) Stop(&g.calls);
        else PlayJingle(kJingles[number], &g.calls);
    } else {
        const bool field = row == kRowField;
        const Effect effect = EffectAt(field ? kFieldEffects : kBattleEffects, number);
        if (EffectPlays(effect.archive, effect.index)) Stop(&g.calls);
        else PlayEffect(field ? kFieldBank : kBattleBank, effect.archive, effect.index,
                        &g.calls);
    }
}

// A held arrow turns one number at once, then after a moment more and more a
// second: twice as many each second, up to a fifth of the row's.
constexpr double kHoldDelay = 0.4, kHoldRate = 8.0, kHoldLeastTop = 20.0;

void StartHold(int row, int side, bool pen) {
    g.hold = {side, row, pen, nds_event_counts().vblank9, 0, 0};
    Turn(row, side);
}

void StepHold() {
    Hold& hold = g.hold;
    const uint64_t now = nds_event_counts().vblank9;
    // A savestate can take the count back.
    const uint64_t passed = now > hold.last ? std::min<uint64_t>(now - hold.last, 10u) : 0u;
    hold.last = now;
    const double elapsed = static_cast<double>(passed) / 60.0;
    hold.seconds += elapsed;
    const double repeating = hold.seconds - kHoldDelay;
    if (repeating <= 0) return;
    const double top = std::max(kHoldLeastTop, kRows[hold.row].count / 5.0);
    hold.progress += std::min(top, kHoldRate * std::exp2(std::min(repeating, 10.0))) * elapsed;
    const int numbers = static_cast<int>(hold.progress);
    hold.progress -= numbers;
    Turn(hold.row, hold.side * numbers);
}

// The arrow of `row` under the pen: -1 left, 1 right, 0 none.
int ArrowAtPen(int row) {
    const bool touching = bus_read_u16(kTouch + 36u) != 0u;
    const int x = touching ? bus_read_u16(kTouch + 32u)
                           : static_cast<int>(bus_read_u32(kTouch + 56u));
    const int y = touching ? bus_read_u16(kTouch + 34u)
                           : static_cast<int>(bus_read_u32(kTouch + 60u));
    // Rows are 16 pixels each, from (16, 8).
    if (y <= 8 + 16 * row || y >= 24 + 16 * row || x <= 16 || x >= 152) return 0;
    const int from_end = g_button_end - (x - 16);
    const int left = kRows[row].left_arrow;
    // A few pixels around each arrow.
    if (from_end <= kRightArrow + 4) return 1;
    return from_end <= left + 5 && from_end > left - 13 ? -1 : 0;
}

// `pen`: 1 a row was touched (the cursor is on it), -2 the Back button.
void PageInput(uint32_t scene, int cursor, int pen) {
    const uint32_t held = bus_read_u16(kPad);
    const uint32_t pressed = held & ~uint32_t{bus_read_u16(kPad + 2u)};
    if (g.hold.pen && pen == 0) {
        if (!bus_read_u16(kTouch + 36u)) g.hold = {};
        else if (ArrowAtPen(g.hold.row) == g.hold.side) StepHold();
        else g.hold.last = nds_event_counts().vblank9;  // slid off: waits
        return;
    }
    if (cursor < 0 || cursor >= kRowCount) return;
    if (pen == 1) {
        g.hold = {};
        const int side = ArrowAtPen(cursor);
        if (side) StartHold(cursor, side, true);
        else PlayOrStop(cursor);
        return;
    }
    if (pressed & kKeysChoose) {
        PlayOrStop(cursor);
        return;
    }
    if ((pressed & kKeysBack) || pen == -2) {
        ClosePage(scene);
        return;
    }
    if (pressed & (kKeyL | kKeyR))
        Turn(cursor, pressed & kKeyL ? -kRows[cursor].step : kRows[cursor].step);
    const uint32_t keys = held & (kKeyLeft | kKeyRight);
    const int side = keys == kKeyLeft ? -1 : keys == kKeyRight ? 1 : 0;
    if (!side) g.hold = {};
    else if ((pressed & keys) || g.hold.side != side || g.hold.row != cursor)
        StartHold(cursor, side, false);
    else StepHold();
}

void MenuInput(uint32_t scene, int cursor, int pen) {
    const uint32_t pressed = bus_read_u16(kPad) & ~uint32_t{bus_read_u16(kPad + 2u)};
    if (!IsOurs(scene, cursor) || (!(pressed & kKeysChoose) && pen != 1)) return;
    g.skip = true;
    // Not in multiplayer, as the greyed out row says.
    g.calls.push_back({kFnSession, 0, 0, 0, [scene](uint32_t session) {
        g.calls.push_front({kFnInSession, session, 0, 0, [scene](uint32_t in_session) {
            if (!in_session) OpenPage(scene);
        }});
    }});
}

}  // namespace

// 0x02186E20, the entry list's builder about to return or, with First
// Completion Records, to add that one: r5 = the scene.
NDS_TITLE_HOOK void Dq9SoundTestEntry(uint32_t* r5) { AddEntry(*r5); }

// 0x02186E3C, its return after adding that: as the ninth it wrote its code
// over the count.
NDS_TITLE_HOOK void Dq9SoundTestLastEntry(uint32_t* r5) {
    if (bus_read_u8(*r5 + kSceneEntries + kSlots - 1u) == kOurCode)
        bus_write_u8(*r5 + kSceneCount, static_cast<uint8_t>(kNinth));
}

// After each read of an entry's code: the ninth's.
NDS_TITLE_HOOK void Dq9SoundTestCode(uint32_t* r0) {
    if (*r0 == kNinth) *r0 = kLastCode;
}
NDS_TITLE_HOOK void Dq9SoundTestTouchedCode(uint32_t* r0) { Dq9SoundTestCode(r0); }
NDS_TITLE_HOOK void Dq9SoundTestStartCode(uint32_t* r0) { Dq9SoundTestCode(r0); }
NDS_TITLE_HOOK void Dq9SoundTestChosenCode(uint32_t* r5) { Dq9SoundTestCode(r5); }

// 0x0218618C, every frame of the menu, after its input step: r0 = the entry
// under the cursor, r4 = what the pen chose, r10 = the scene. True: call a
// game function; the hook jumps to a `pop {r3, pc}`, given its address, with
// lr = this instruction, so it comes back here for the next.
NDS_TITLE_HOOK bool Dq9SoundTestInput(uint32_t* r0, uint32_t* r1, uint32_t* r2,
                                      uint32_t* r4, uint32_t* r10, uint32_t* sp,
                                      uint32_t* lr) {
    static std::function<void(uint32_t)> then;
    const uint32_t scene = *r10;
    if (g.busy) {
        if (then) {
            const std::function<void(uint32_t)> run = std::move(then);
            then = nullptr;
            run(*r0);
        }
    } else {
        const int cursor = static_cast<int>(*r0), pen = static_cast<int>(*r4);
        g.skip = g.open;
        if (g.open) PageInput(scene, cursor, pen);
        else MenuInput(scene, cursor, pen);
        if (g.calls.empty()) return false;
        g.busy = true;
    }
    if (g.calls.empty()) {
        g.busy = false;
        *r0 = static_cast<uint32_t>(Cursor(scene));
        return false;
    }
    Call call = std::move(g.calls.front());
    g.calls.pop_front();
    then = std::move(call.then);
    *r0 = call.r0;
    *r1 = call.r1;
    *r2 = call.r2;
    *lr = kInputReturn;
    *sp -= 8u;
    bus_write_u32(*sp, call.r3);
    bus_write_u32(*sp + 4u, call.function);
    return true;
}

// 0x021861AC, before the menu looks at A and B. True: the frame's input was
// ours, on to the end.
NDS_TITLE_HOOK bool Dq9SoundTestSkip() {
    const bool skip = g.skip;
    g.skip = false;
    return skip;
}

// 0x02188768 in the rows' drawing: r7 = the row's code, r10 = the scene.
NDS_TITLE_HOOK void Dq9SoundTestDrawRow(uint32_t* r7, uint32_t* r10) {
    Dq9SoundTestCode(r7);
    if (g.open && *r7 < static_cast<uint32_t>(kRowCount)) {
        const Row& row = kRows[*r7];
        char number[16];
        std::snprintf(number, sizeof(number), "%d/%d", g.number[*r7] + 1, row.count);
        Paint(*r10, *r7, Text(row.text), number, row.left_arrow);
    } else if (*r7 == kOurCode) {
        Paint(*r10, kOurCode, Text("title"), "", 0);
    }
}

// 0x021887D4, reached in multiplayer only: r7 = the row's code, r8 = its look
// (3 greyed out).
NDS_TITLE_HOOK void Dq9SoundTestGreyRow(uint32_t* r7, uint32_t* r8) {
    if (*r7 == kOurCode) *r8 = 3u;
}

// 0x0218898C in the scroll arrows' drawing: r1 = the first entry shown, which
// picks the arrows from a table for up to 8 entries (0 down, 1 both, 2 up).
NDS_TITLE_HOOK void Dq9SoundTestArrows(uint32_t* r1, uint32_t* r10) {
    if (Count(*r10) > kSlots && *r1 >= 2u) *r1 -= 1u;
}

// 0x02186C08, the pen on the down arrow, `bcs` past it once the first entry
// shown (r1) is 2, the last for 8 entries. The count is tested after it.
NDS_TITLE_HOOK void Dq9SoundTestScroll(uint32_t* r1, uint32_t* r6, uint32_t* cpsr) {
    if (Count(*r6) > kSlots && *r1 == 2u) *cpsr &= ~(1u << 29);
}
