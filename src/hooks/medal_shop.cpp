// Cap'n Max Meddlin's mini medal swaps: an amount per item, where the game
// only gives one at a time. Choosing an item opens the same windows as the
// other shops' (overlay 3, 0x02178910, laid out by menu/bm_shop.gp2) over the
// greyed list: "How many?", the amount and its two arrows, and below it the
// cost with Confirm and Cancel. Up and down change the amount by one, left
// goes to the most and right to one, as in the shops; the pen on an arrow does
// the same as up and down, for as long as it is held. The most is what the
// medals held pay for and the 99 of an item the bag has room for.
//
// The shop is menu/medal.stb with its handlers in overlay 4 (scene handler
// table 0x02170038). Its list is grid 14 in panels 12 and 13, over the six
// entries of the table at 0x0216FFF8 ({u16 medals, u16 item}):
// - handler 16 (0x021680CC) counts the medals held and fills the list;
// - handler 33 (0x02168670), an item chosen, goes to the script's label 105,
//   which closes the list. The hook at its entry replaces it: it first shows
//   the windows, made of panels, cells and sprites it creates in the list's
//   own widget groups (the script empties them with the list), and is the
//   scene's running handler until an answer. It calls the game's functions as
//   options_row.cpp does, through a `bx r12`;
// - handler 21 (0x02168318), run by label 105: has 0x02167B78 set the
//   messages' numbers and goes on to the Yes/No question, or to "not enough";
// - handler 24 (0x02168400), Yes: takes the medals and gives the item.
// The messages name one item ("a prayer ring"); with more, their text is
// rewritten on its way to the message window with the shops' own tags for an
// amount ("3 prayer rings").
// See config/hooks/dq9_arm9_ov004.toml and dq9_arm9_ov011.toml.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "io.h"
#include "lang.h"
#include "options_model.h"
#include "title_hooks.h"

namespace {

constexpr uint32_t kSwaps = 0x0216FFF8u;
constexpr uint32_t kSwapSize = 4u;
constexpr int kSwapCount = 6;
constexpr int kMaxItem = 99;

// The scene and its widgets (options_row.cpp).
constexpr uint32_t kSceneLabel = 0x10Cu;
constexpr uint32_t kSceneWidgets = 0x118u;
constexpr uint32_t kRunningHandlerReturn = 0x02184AA8u;
constexpr uint32_t kWidgetType = 0x04u, kWidgetId = 0x06u, kWidgetNext = 0x18u;
constexpr uint32_t kTypeSprite = 1u, kTypePanel = 6u, kTypeGrid = 7u,
                   kTypeCell = 8u;
constexpr uint32_t kListGrid = 14u, kListPanels[] = {12u, 13u};
constexpr uint32_t kCellGroup = 2u, kPanelGroup = 3u;  // as the list's
constexpr uint32_t kWidgetFlags = 0x0Cu;
constexpr uint8_t kPanelPaged = 0x04u;   // a panel's flag: draws "n/N"
constexpr uint8_t kWidgetHidden = 0x08u;
constexpr uint8_t kWidgetNoInput = 0x10u;
constexpr uint32_t kGridRow = 0x28u;
constexpr uint32_t kCellText = 0x20u;    // string, 0 = the table's text
constexpr uint32_t kCellTable = 0x36u;   // u16: the text table's widget
constexpr uint32_t kCellAlign = 0x45u;   // u8, bits 1-6: 2 right, 3 centred
constexpr uint32_t kSpriteX = 0x28u, kSpriteY = 0x2Cu;  // 20.12
constexpr uint32_t kSpritePriority = 0x39u;             // s8, -1 = the cell's
// The panel's window: its palette, 1 = greyed, and bit 0 = open.
constexpr uint32_t kPanelWindow = 0x20u;
constexpr uint32_t kWindowPalette = 0xC2u, kWindowOpen = 0xC5u;

// The script's labels and tables.
constexpr uint32_t kLabelChosen = 105u;
constexpr uint32_t kTextTable = 3u;
constexpr uint32_t kMiniMedalsText = 100u;  // "Mini Medals"

// Guest functions.
constexpr uint32_t kFnChosen = 0x02168670u;       // the hooked handler
constexpr uint32_t kFnNewCell = 0x0216AFB0u;
// The script's command 10, a new panel: seven {u32 0, u32 value} in r0.
constexpr uint32_t kFnNewPanel = 0x02185318u;
// Command 26, a new sprite: {id, group, pac, cell} in the same way.
constexpr uint32_t kFnNewSprite = 0x02185D04u;
constexpr uint32_t kFnPanelClose = 0x021F8120u;   // (panel)
constexpr uint32_t kFnPanelOpen = 0x021F7EB8u;
constexpr uint32_t kFnEffect = 0x0205EAB0u;       // (effects, index, handle)
constexpr uint32_t kEffects = 0x02108760u, kEffectChoose = 1u;

// The two windows, in tiles, as the shops'. Their pixels go after the list's
// (2976 + 30 x 12 tiles of 32 bytes) in the text layer's memory.
constexpr int kWindowX = 17, kAmountY = 2, kCostY = 8;
constexpr uint32_t kWindowW = 14u, kWindowH = 6u;
constexpr uint32_t kAmountVram = 2976u + 30u * 12u * 32u;
constexpr uint32_t kCostVram = kAmountVram + kWindowW * kWindowH * 32u;

// Widget ids unused by medal.stb.
constexpr uint32_t kAmountPanel = 90u, kCostPanel = 91u;
constexpr uint32_t kFirstCell = 92u, kFirstSprite = 96u;
enum Cell { kHowMany, kAmount, kMedals, kCost, kCells };
enum Sprite { kUp, kDown, kConfirm, kCancel, kSprites };
// The shops' arrows and buttons are also in the pac the script loads as 1
// (ani/obj_tm.gp2): their cells there.
constexpr uint32_t kSpritePac = 1u;
constexpr uint32_t kSpriteCells[kSprites] = {13u, 14u, 11u, 16u};

// On the screen, in pixels, from overlay 3.
struct Box { int x0, y0, x1, y1; };    // x1 and y1 included
constexpr int kArrowX = 152, kUpY = 38, kDownY = 48, kButtonsY = 98;
constexpr Box kUpBox = {148, 36, 167, 45}, kDownBox = {148, 48, 167, 57};
// Where the buttons are in each language, inside the window (0x0217FAD4).
struct Buttons { int confirm, cancel, confirm_width, cancel_width; };
constexpr Buttons kButtons[] = {
    {8, 64, 40, 40},  // English
    {8, 64, 40, 40},  // French
    {8, 64, 24, 32},  // German
    {4, 58, 48, 48},  // Italian
    {4, 58, 48, 48},  // Spanish
};

// The pad: +0 held, +2 held on the previous frame.
constexpr uint32_t kPadHeld = 0x02114E30u, kPadPrevious = 0x02114E32u;
constexpr uint32_t kKeyA = 0x001u, kKeyB = 0x002u;
constexpr uint32_t kKeyRight = 0x010u, kKeyLeft = 0x020u;
constexpr uint32_t kKeyUp = 0x040u, kKeyDown = 0x080u;
// The touch manager: +85 a press began this frame, +95 and +36 touching, its
// position as 0x02012A94 reads it.
constexpr uint32_t kTouch = 0x02114E54u;
// Frames an arrow is held before it repeats, and between repeats.
constexpr uint32_t kRepeatDelay = 20u, kRepeatEvery = 6u;

// The inventory (docs: ctx + 0x2A04): the bag's ids and quantities, then the
// equipment bag's eight categories.
constexpr uint32_t kInventory = 0x020F5DDCu;
constexpr uint32_t kBagIds = kInventory + 12u, kBagCounts = kInventory + 316u;
constexpr uint32_t kBagSlots = 152u;
constexpr uint32_t kEquipment = kInventory + 468u;
constexpr uint32_t kEquipmentIds = 3024u, kEquipmentCounts = 3056u,
                   kEquipmentSlots = 3088u;
constexpr uint32_t kEquipmentKinds = 8u;

// Free guest memory: the end of overlay slot 0, past overlay 4's bss
// (options_row.cpp).
constexpr uint32_t kCellTexts = 0x02182000u;  // kCells strings
constexpr uint32_t kCellTextSize = 0x80u;
constexpr uint32_t kCommandArgs = 0x02182380u;  // 7 x 8 bytes
constexpr uint32_t kMessageText = 0x02182400u;
constexpr uint32_t kMessageTextSize = 0x600u;

constexpr uint32_t kJapanese = 6u, kGerman = 3u;

int g_held = 0;    // medals, when the list was last filled
int g_buying = 1;  // of the item chosen, until the list is back
int g_giving = 1;  // the same, for the one item handed over after Yes

struct Window {
    bool open = false;
    bool drawn = false;  // takes input from the frame after
    uint32_t scene = 0;
    int price = 1, amount = 1, most = 1;
    int hold = 0;  // the arrow held: 1 up, -1 down
    bool hold_pen = false;
    bool nudged = false;  // the arrow just used is drawn a pixel off
    bool closing = false;
    int chosen = 0;  // closing: the amount confirmed, 0 = cancelled
    uint32_t hold_next = 0;
};

Window g_window;

// Calls to the game's functions, made one after the other by the hook on
// handler 33 (options_row.cpp has the same).
struct GuestCall {
    uint32_t target = 0;  // 0: only run `then`
    std::vector<uint32_t> args;
    std::function<void(uint32_t r0)> then;
};

struct Driver {
    bool waiting = false;
    uint32_t saved_lr = 0, saved_sp = 0, call_sp = 0;
    std::deque<GuestCall> queue;
    std::function<void(uint32_t)> then;
};

Driver g_driver;

void Call(uint32_t target, std::vector<uint32_t> args,
          std::function<void(uint32_t)> then = nullptr) {
    g_driver.queue.push_back({target, std::move(args), std::move(then)});
}

void Then(std::function<void(uint32_t)> fn) {
    g_driver.queue.push_back({0u, {}, std::move(fn)});
}

bool InMainRam(uint32_t address) {
    return address >= 0x02000000u && address < 0x02400000u;
}

uint32_t FindTyped(uint32_t scene, uint32_t id, uint32_t type) {
    uint32_t w = bus_read_u32(scene + kSceneWidgets);
    for (int i = 0; i < 256 && InMainRam(w); ++i) {
        if (bus_read_u16(w + kWidgetId) == id)
            return bus_read_u16(w + kWidgetType) == type ? w : 0;
        w = bus_read_u32(w + kWidgetNext);
    }
    return 0;
}

// The row of a table entry's address, -1 when it is not one.
int SwapRow(uint32_t entry) {
    if (entry < kSwaps || entry >= kSwaps + kSwapCount * kSwapSize) return -1;
    return static_cast<int>((entry - kSwaps) / kSwapSize);
}

int CountIn(uint32_t ids, uint32_t counts, uint32_t slots, uint16_t item) {
    if (!InMainRam(ids) || !InMainRam(counts)) return 0;
    for (uint32_t i = 0; i < slots; ++i)
        if (bus_read_u16(ids + 2u * i) == item) return bus_read_u8(counts + i);
    return 0;
}

int InBag(uint16_t item) {
    int count = CountIn(kBagIds, kBagCounts, kBagSlots, item);
    for (uint32_t k = 0; k < kEquipmentKinds; ++k)
        count += CountIn(bus_read_u32(kEquipment + kEquipmentIds + 4u * k),
                         bus_read_u32(kEquipment + kEquipmentCounts + 4u * k),
                         bus_read_u16(kEquipment + kEquipmentSlots + 2u * k),
                         item);
    return count;
}

std::string ReadString(uint32_t address, uint32_t size) {
    std::string text;
    if (!InMainRam(address)) return text;
    for (uint32_t i = 0; i < size; ++i) {
        const char c = static_cast<char>(bus_read_u8(address + i));
        if (!c) break;
        text += c;
    }
    return text;
}

void ReplaceAll(std::string* text, const std::string& from,
                const std::string& to) {
    for (size_t at = text->find(from); at != std::string::npos;
         at = text->find(from, at + to.size()))
        text->replace(at, from.size(), to);
}

// A message about one item, about <val_4> of them.
std::string PluralMessage(std::string text) {
    const uint32_t language = dq9::TextLanguage();
    if (language == kJapanese) {
        ReplaceAll(&text, "<SGL_I_NAME>",
                   "<SGL_I_NAME>\x81\x40<val_4>\x8C\xC2");
        return text;
    }
    const std::string nominative =
        language == kGerman ? "<val_4> <INDEF_ART_PLR_NOM_I_NAME>"
                            : "<val_4> <PLR_I_NAME>";
    const std::string accusative =
        language == kGerman ? "<val_4> <INDEF_ART_PLR_ACC_I_NAME>"
                            : nominative;
    for (const char* article : {"INDEF", "DEF"}) {
        for (const char* form : {"", "ACC_", "NOM_"}) {
            const std::string tag = std::string("<") + article + "_ART_SGL_" +
                                    form + "I_NAME>";
            const std::string& plural =
                std::strcmp(form, "ACC_") == 0 ? accusative : nominative;
            ReplaceAll(&text, "<Cap>" + tag, plural);
            ReplaceAll(&text, tag, plural);
        }
    }
    // The verb: the branch for names that are plural themselves, where the
    // language has one.
    const std::string kIf = "<IF_I_NAME_PLRNOUN>", kElse = "<ELSE_NOT_PLRNOUN>",
                      kEnd = "<ENDIF_PLRNOUN>";
    for (;;) {
        const size_t a = text.find(kIf);
        if (a == std::string::npos) break;
        const size_t b = text.find(kElse, a), c = text.find(kEnd, a);
        if (b == std::string::npos || c == std::string::npos || b > c) break;
        text = text.substr(0, a) +
               text.substr(a + kIf.size(), b - a - kIf.size()) +
               text.substr(c + kEnd.size());
    }
    ReplaceAll(&text, " est <`a> toi", " sont <`a> toi");  // French
    ReplaceAll(&text, "geh<:o>rt Euch", "geh<:o>ren Euch");  // German
    return text;
}

// ---- The window ----------------------------------------------------------

void SetText(Cell cell, const std::string& text) {
    const uint32_t w = FindTyped(g_window.scene, kFirstCell + cell, kTypeCell);
    if (!w) return;
    const uint32_t address = kCellTexts + cell * kCellTextSize;
    dq9::options::WriteString(address, kCellTextSize, text);
    bus_write_u32(w + kCellText, address);
}

void NewCell(Cell cell, uint32_t panel, uint32_t x, uint32_t y, uint32_t font,
             uint32_t align) {
    const uint32_t scene = g_window.scene;
    Call(kFnNewCell,
         {scene, kFirstCell + cell, kCellGroup, panel, kMiniMedalsText, x, y,
          font, 1u},
         [scene, cell, align](uint32_t) {
             const uint32_t w = FindTyped(scene, kFirstCell + cell, kTypeCell);
             if (!w) return;
             bus_write_u16(w + kCellTable, kTextTable);
             bus_write_u8(w + kCellAlign, static_cast<uint8_t>(
                 (bus_read_u8(w + kCellAlign) & 0x81u) | (align << 1)));
         });
}

// Runs one of the script's commands: {u32 0, u32 value} per argument.
void Command(uint32_t target, std::vector<uint32_t> args,
             std::function<void(uint32_t)> then) {
    Then([target, args = std::move(args), then = std::move(then)](uint32_t) {
        uint32_t at = kCommandArgs;
        for (uint32_t value : args) {
            bus_write_u32(at, 0u);
            bus_write_u32(at + 4u, value);
            at += 8u;
        }
        g_driver.queue.push_front({target, {kCommandArgs}, then});
    });
}

// Made as the script makes the list's panels (label 102).
void NewPanel(uint32_t id) {
    const uint32_t scene = g_window.scene;
    Command(kFnNewPanel, {id, kPanelGroup, 10u, kWindowW, kWindowH, 11u, 1u},
            [scene, id](uint32_t) {
                if (const uint32_t w = FindTyped(scene, id, kTypePanel))
                    bus_write_u8(w + kWidgetFlags,
                                 bus_read_u8(w + kWidgetFlags) & ~kPanelPaged);
            });
}

void NewSprite(Sprite sprite) {
    const uint32_t scene = g_window.scene;
    Command(kFnNewSprite,
            {kFirstSprite + sprite, kCellGroup, kSpritePac,
             kSpriteCells[sprite]},
            [scene, sprite](uint32_t) {
                const uint32_t w =
                    FindTyped(scene, kFirstSprite + sprite, kTypeSprite);
                if (!w) return;
                bus_write_u8(w + kSpritePriority, 0u);  // over the windows
                bus_write_u8(w + kWidgetFlags,
                             bus_read_u8(w + kWidgetFlags) | kWidgetHidden);
            });
}

void ShowSprite(Sprite sprite, int x, int y) {
    const uint32_t w =
        FindTyped(g_window.scene, kFirstSprite + sprite, kTypeSprite);
    if (!w) return;
    bus_write_u32(w + kSpriteX, static_cast<uint32_t>(x) << 12);
    bus_write_u32(w + kSpriteY, static_cast<uint32_t>(y) << 12);
    bus_write_u8(w + kWidgetFlags,
                 bus_read_u8(w + kWidgetFlags) & ~kWidgetHidden);
}

const Buttons& ButtonsNow() {
    const uint32_t language = dq9::TextLanguage();
    const uint32_t count = sizeof(kButtons) / sizeof(kButtons[0]);
    return kButtons[language >= 1u && language <= count ? language - 1u : 0u];
}

// `used`: the arrow just used, 1 up, -1 down.
void ShowSprites(int used) {
    const int up = used > 0 ? 1 : 0, down = used < 0 ? 1 : 0;
    const Buttons& b = ButtonsNow();
    ShowSprite(kUp, kArrowX + up, kUpY + up);
    ShowSprite(kDown, kArrowX + down, kDownY + down);
    ShowSprite(kConfirm, 8 * kWindowX + b.confirm, kButtonsY);
    ShowSprite(kCancel, 8 * kWindowX + b.cancel, kButtonsY);
}

// The list behind the windows: greyed and without input, or as it was.
void HoldList(bool hold) {
    const uint32_t scene = g_window.scene;
    for (uint32_t id : kListPanels)
        if (const uint32_t w = FindTyped(scene, id, kTypePanel))
            bus_write_u16(w + kPanelWindow + kWindowPalette, hold ? 1u : 0u);
    if (const uint32_t w = FindTyped(scene, kListGrid, kTypeGrid)) {
        const uint8_t flags = bus_read_u8(w + kWidgetFlags);
        bus_write_u8(w + kWidgetFlags,
                     hold ? static_cast<uint8_t>(flags | kWidgetNoInput)
                          : static_cast<uint8_t>(flags & ~kWidgetNoInput));
    }
}

void OpenPanel(uint32_t id, uint32_t vram, uint32_t y) {
    const uint32_t scene = g_window.scene;
    const uint32_t panel = FindTyped(scene, id, kTypePanel);
    if (!panel) return;
    Call(kFnPanelOpen, {panel, scene, vram, static_cast<uint32_t>(kWindowX), y,
                        kWindowW, kWindowH, 0u, 1u, 0u});
}

// Writes the numbers and draws both windows, opening them the first time.
void Draw() {
    SetText(kAmount, std::to_string(g_window.amount));
    SetText(kCost, std::to_string(g_window.amount * g_window.price));
    OpenPanel(kAmountPanel, kAmountVram, kAmountY);
    OpenPanel(kCostPanel, kCostVram, kCostY);
}

// The widgets stay, for the next item: only the script can empty their groups.
// `amount`: confirmed, 0 when cancelled. The list takes its input after this
// in the same frame, so it stays held for that one (Closed).
void Close(int amount) {
    const uint32_t scene = g_window.scene;
    g_window.closing = true;
    g_window.chosen = amount;
    for (uint32_t id : {kAmountPanel, kCostPanel})
        if (const uint32_t w = FindTyped(scene, id, kTypePanel))
            Call(kFnPanelClose, {w});
    for (uint32_t i = 0; i < kSprites; ++i)
        if (const uint32_t w = FindTyped(scene, kFirstSprite + i, kTypeSprite))
            bus_write_u8(w + kWidgetFlags,
                         bus_read_u8(w + kWidgetFlags) | kWidgetHidden);
}

// On to the question about `amount` of the item, or to "not enough medals".
void Ask(uint32_t scene, int amount) {
    g_buying = amount;
    bus_write_u32(scene + kSceneLabel, kLabelChosen);
}

void Closed(uint32_t scene) {
    g_window.open = false;
    HoldList(false);
    if (g_window.chosen) Ask(scene, g_window.chosen);
}

bool WidgetsMade(uint32_t scene) {
    for (uint32_t id : {kAmountPanel, kCostPanel})
        if (!FindTyped(scene, id, kTypePanel)) return false;
    for (uint32_t i = 0; i < kCells; ++i)
        if (!FindTyped(scene, kFirstCell + i, kTypeCell)) return false;
    for (uint32_t i = 0; i < kSprites; ++i)
        if (!FindTyped(scene, kFirstSprite + i, kTypeSprite)) return false;
    return true;
}

// An item was chosen: the grid runs this in the middle of its own frame, so
// the windows are only made in the next one (Open).
void Begin(uint32_t scene) {
    g_window = Window{};
    g_window.scene = scene;
    const uint32_t grid = FindTyped(scene, kListGrid, kTypeGrid);
    const uint32_t row = grid ? bus_read_u16(grid + kGridRow) : ~0u;
    if (row >= static_cast<uint32_t>(kSwapCount)) {
        Ask(scene, 1);
        return;
    }
    const uint32_t entry = kSwaps + row * kSwapSize;
    const int price = std::max<int>(bus_read_u16(entry), 1);
    if (g_held < price) {
        Ask(scene, 1);
        return;
    }
    g_window.open = true;
    g_window.price = price;
    g_window.most = std::max(
        std::min(g_held / price, kMaxItem - InBag(bus_read_u16(entry + 2u))),
        1);
    HoldList(true);
}

void Open(uint32_t scene) {
    if (!FindTyped(scene, kAmountPanel, kTypePanel)) {
        NewPanel(kAmountPanel);
        NewPanel(kCostPanel);
        // The shops' places and fonts; "Mini Medals" is where they have
        // nothing, the cost's unit being a G after the number there.
        NewCell(kHowMany, kAmountPanel, 4u * kWindowW, 4u, 10u, 3u);
        NewCell(kAmount, kAmountPanel, 48u, 25u, 10u, 2u);
        NewCell(kMedals, kCostPanel, 8u, 14u, 8u, 0u);
        NewCell(kCost, kCostPanel, 104u, 14u, 8u, 2u);
        for (uint32_t i = 0; i < kSprites; ++i)
            NewSprite(static_cast<Sprite>(i));
    }
    Then([scene](uint32_t) {
        if (!WidgetsMade(scene)) {
            std::fprintf(stderr, "[medal shop] no room for the window\n");
            Close(1);
            return;
        }
        SetText(kHowMany,
                dq9::Tr("medal_shop", "how_many", dq9::TextLanguage()));
        Draw();
        ShowSprites(0);
    });
}

bool In(const Box& b, int x, int y) {
    return x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1;
}

Box ButtonBox(int x, int width) {
    return {8 * kWindowX + x, 93, 8 * kWindowX + x + width, 110};
}

void PenPosition(int* x, int* y) {
    if (bus_read_u16(kTouch + 36u)) {
        *x = bus_read_u16(kTouch + 32u);
        *y = bus_read_u16(kTouch + 34u);
    } else {
        *x = static_cast<int>(bus_read_u32(kTouch + 56u));
        *y = static_cast<int>(bus_read_u32(kTouch + 60u));
    }
}

// Once per frame while the windows are open.
void Frame(uint32_t scene) {
    Window& w = g_window;
    if (w.closing) {
        Closed(scene);
        return;
    }
    if (!w.drawn) {
        w.drawn = true;
        Open(scene);
        return;
    }
    if (w.nudged) {
        w.nudged = false;
        ShowSprites(0);
    }
    const uint32_t held = bus_read_u16(kPadHeld);
    const uint32_t pressed = held & ~bus_read_u16(kPadPrevious);
    const bool pen_pressed = bus_read_u8(kTouch + 85u) != 0u;
    const bool pen_down =
        bus_read_u8(kTouch + 95u) != 0u && bus_read_u16(kTouch + 36u) != 0u;
    int x = -1, y = -1;
    if (pen_pressed || pen_down) PenPosition(&x, &y);
    const int pen_arrow = In(kUpBox, x, y) ? 1 : In(kDownBox, x, y) ? -1 : 0;
    const Buttons& b = ButtonsNow();

    if ((pressed & kKeyA) ||
        (pen_pressed && In(ButtonBox(b.confirm, b.confirm_width), x, y))) {
        Call(kFnEffect, {kEffects, kEffectChoose, 0u});
        Close(w.amount);
        return;
    }
    if ((pressed & kKeyB) ||
        (pen_pressed && In(ButtonBox(b.cancel, b.cancel_width), x, y))) {
        Close(0);
        return;
    }

    const uint32_t now = static_cast<uint32_t>(nds_event_counts().vblank9);
    int amount = w.amount;
    if (pressed & kKeyLeft) {
        amount = w.most;
    } else if (pressed & kKeyRight) {
        amount = 1;
    } else if ((pressed & (kKeyUp | kKeyDown)) || (pen_pressed && pen_arrow)) {
        w.hold_pen = !(pressed & (kKeyUp | kKeyDown));
        w.hold = w.hold_pen ? pen_arrow : (pressed & kKeyUp) ? 1 : -1;
        w.hold_next = now + kRepeatDelay;
        amount += w.hold;
    } else if (w.hold) {
        const bool still =
            w.hold_pen ? pen_down && pen_arrow == w.hold
                       : (held & (w.hold > 0 ? kKeyUp : kKeyDown)) != 0u;
        if (!still) {
            w.hold = 0;
        } else if (static_cast<int32_t>(now - w.hold_next) >= 0) {
            w.hold_next = now + kRepeatEvery;
            amount += w.hold;
        }
    }
    amount = std::clamp(amount, 1, w.most);
    if (amount == w.amount) return;
    ShowSprites(amount > w.amount ? 1 : -1);
    w.nudged = true;
    w.amount = amount;
    Draw();
}

bool WindowShown(uint32_t scene) {
    if (!g_window.open || g_window.scene != scene) return false;
    if (!g_window.drawn || g_window.closing) return true;
    const uint32_t panel = FindTyped(scene, kAmountPanel, kTypePanel);
    return panel && (bus_read_u8(panel + kPanelWindow + kWindowOpen) & 1u) &&
           WidgetsMade(scene);
}

}  // namespace

// Handler 16: r0 = the medals held.
NDS_TITLE_HOOK void Dq9MedalShopList(uint32_t* r0) {
    g_held = static_cast<int32_t>(*r0);
}

// Handler 33's entry (r0 = the scene), run when an item is chosen and then
// every frame while the window is open. True: call *r12 (the hook jumps to a
// `bx r12`) with lr = this instruction, which brings the call back here.
// False: return to the handler's caller, with 1 to be run again next frame.
NDS_TITLE_HOOK bool Dq9MedalShopChosen(uint32_t* r0, uint32_t* r1, uint32_t* r2,
                                       uint32_t* r3, uint32_t* r12,
                                       uint32_t* sp, uint32_t* lr) {
    Driver& d = g_driver;
    if (d.waiting && *sp == d.call_sp) {
        d.waiting = false;
        if (auto then = std::move(d.then)) then(*r0);
    } else {
        d = Driver{};
        d.saved_lr = *lr;
        d.saved_sp = *sp;
        const uint32_t scene = *r0;
        if (d.saved_lr == kRunningHandlerReturn && WindowShown(scene))
            Frame(scene);
        else
            Begin(scene);
    }
    while (!d.queue.empty()) {
        GuestCall call = std::move(d.queue.front());
        d.queue.pop_front();
        if (!call.target) {
            if (call.then) call.then(0u);
            continue;
        }
        uint32_t* const regs[] = {r0, r1, r2, r3};
        for (size_t i = 0; i < 4; ++i)
            *regs[i] = i < call.args.size() ? call.args[i] : 0u;
        d.call_sp = (d.saved_sp - 0x40u) & ~7u;
        for (size_t i = 4; i < call.args.size(); ++i)
            bus_write_u32(d.call_sp + 4u * static_cast<uint32_t>(i - 4),
                          call.args[i]);
        *sp = d.call_sp;
        *lr = kFnChosen;
        *r12 = call.target;
        d.then = std::move(call.then);
        d.waiting = true;
        return true;
    }
    *sp = d.saved_sp;
    *lr = d.saved_lr;
    *r0 = g_window.open ? 1u : 0u;
    d = Driver{};
    return false;
}

// 0x02167B78 sets the messages' <val_4> (r2), which the swaps' messages do
// not use: the amount. r5 = the swap, or something else for the prizes and
// the messages about no item.
NDS_TITLE_HOOK void Dq9MedalShopAmount(uint32_t* r2, uint32_t* r5) {
    if (SwapRow(*r5) < 0) g_buying = 1;
    else *r2 = static_cast<uint32_t>(g_buying);
    g_giving = 1;
}

// The same function's <val_3>, the price.
NDS_TITLE_HOOK void Dq9MedalShopPrice(uint32_t* r2, uint32_t* r5) {
    if (SwapRow(*r5) >= 0) *r2 *= static_cast<uint32_t>(g_buying);
}

// Handler 24: r1 = the medals to take.
NDS_TITLE_HOOK void Dq9MedalShopPay(uint32_t* r1) {
    *r1 *= static_cast<uint32_t>(g_buying);
    g_giving = g_buying;
}

// 0x02167A6C, shared with the prizes: r2 = how many of the item to give.
NDS_TITLE_HOOK void Dq9MedalShopGive(uint32_t* r2) {
    *r2 = static_cast<uint32_t>(g_giving);
    g_giving = 1;
}

// The script command that shows message r6 (r1 = its text).
NDS_TITLE_HOOK void Dq9MedalShopMessage(uint32_t* r1, uint32_t* r6) {
    constexpr uint32_t kConfirm = 130u, kBought = 140u;
    if (g_buying < 2 || (*r6 != kConfirm && *r6 != kBought)) return;
    const std::string text =
        PluralMessage(ReadString(*r1, kMessageTextSize));
    if (text.empty() || text.size() >= kMessageTextSize) return;
    dq9::options::WriteString(kMessageText, kMessageTextSize, text);
    *r1 = kMessageText;
}
