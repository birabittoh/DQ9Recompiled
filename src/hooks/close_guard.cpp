// The confirmation before closing the game (ndsrecomp runner/src/
// close_prompt.h): what a close asks about, and whether it may offer a quick
// save instead of only quitting. And the autosave (Quality of life >
// Autosave), which makes the same quick save in the background.
//
// The prompter runs on the frontend's thread while the guest does not, so it
// cannot read guest RAM: the field state is sampled every frame instead (the
// pad update's hook, mouse_menus.cpp's Dq9MessageTopClick), into the atomics
// below. What a close asks about then follows from that sample alone, so
// nothing here changes guest behaviour -- it only answers a question the
// frontend asked, and quits or saves when it does.
//
// * In battle, on the title, in a movie or while joining another player's
//   world: all of it would be lost, so the prompt offers nothing but Quit.
// * Anywhere in the overworld, also in multiplayer: the game's quick save can
//   resume it, so the prompt offers that too. A guest's is another kind of
//   save, see SaveKind.
// * Either way it says how much play would be lost: the emulated time since
//   the last save (any of them: the church's, a quick save, an autosave), or
//   since the game was started from the title.
// * On the church's "turn the power OFF" screen, and in a game started from the
//   debug menu, which saves nothing: nothing is asked, it closes.
//
// The autosave makes a quick save after a battle, when the story or a quest
// moves on and on entering another area (see Autosave), while the game plays
// on: the book and quill turns in the bottom-right corner until it is written.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "close_prompt.h"
#include "io.h"
#include "dq9_scene.h"
#include "lang.h"
#include "shared_story.h"
#include "sjis.h"
#include "title_hooks.h"
#include "title_settings.h"

void Dq9FieldCall(uint32_t target, std::vector<uint32_t> args,
                  std::function<void(uint32_t r0)> then);  // language.cpp
bool Dq9DebugSession();                                    // debug_menu.cpp

namespace {


// The camp menu's Save page runs the game's own quick save as a state machine
// (ov camp 0x02169EFC, state 100): 0x020AAD2C(state, buffer, 0, 1) once per
// pass until it returns 1, `state` being 8 zeroed bytes (0x020A9EB4). A
// guest's has other arguments, see SaveKind.
constexpr uint32_t kSaveStep = 0x020AAD2Cu;
constexpr uint32_t kSaveBuffer = 0x0211E33Cu;  // its dword_216A2F4
constexpr uint32_t kHeap = 0x02114E20u;        // the save's own heap
constexpr uint32_t kHeapAlloc = 0x02012D98u;   // (heap, size): memory or 0
constexpr uint32_t kHeapFree = 0x02012DB4u;    // (heap, memory)

// The save's first step (its state 0) calls 0x0202F7B8, which cancels every
// file load still pending and leaves the file manager suspended (flag 4 at
// +1932, which only the camp menu's 0x0202F7D8/0x0202F7F8 pair lifts). So
// the camp menu waits (its state 99) until the manager has no load pending,
// its count at +292: an area still loading (getting off the Starflight
// Express) would otherwise never finish, and the game hangs.
constexpr uint32_t kFileManager = 0x02104308u;  // pointer, 0x0202F7A8
constexpr uint32_t kFilesPending = 292u;

bool FileLoadsPending() {
    const uint32_t manager = bus_read_u32(kFileManager);
    if (manager < 0x02000000u || manager + kFilesPending + 4u > 0x02400000u) return true;
    return bus_read_u32(manager + kFilesPending) != 0u;
}

// The church's book and quill (data/ani/pen.pac, docs/re/models.md "The book
// and quill"), shown while the quick save runs instead of the spinner. The
// pack is a Nitro cell pack (NCER + NCGR + NCLR) with an animation bank
// (NANR): the sequence's frames name a cell each and a duration in 1/60 s.
// Read from the cartridge here, decoded once, as rectangles of one colour (a
// row's run of equal pixels); no copy of the art is kept in the sources.
constexpr char kBookFile[] = "data/ani/pen.pac";
constexpr int kBookSequence = 1;  // 0 is a trail of sparks, 1 the book
constexpr int kBookScale = 2;

struct Book {
    int w = 0, h = 0;
    std::vector<NdsCloseFrame> frames;
};

uint32_t Le(const uint8_t* p, int bytes) {
    uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

const uint8_t* Find(const uint8_t* d, uint32_t size, const char* tag) {
    for (uint32_t i = 0; i + 4 <= size; ++i)
        if (std::memcmp(d + i, tag, 4) == 0) return d + i;
    return nullptr;
}

// One cell: its pixels (0 = clear) on a canvas, and where its top left lies.
struct Cell {
    int x0 = 0, y0 = 0, w = 0, h = 0;
    std::vector<uint32_t> argb;
};

bool DecodeCells(const uint8_t* d, uint32_t size, std::vector<Cell>* out) {
    static const int kSize[4][4][2] = {{{8, 8}, {16, 16}, {32, 32}, {64, 64}},
                                       {{16, 8}, {32, 8}, {32, 16}, {64, 32}},
                                       {{8, 16}, {8, 32}, {16, 32}, {32, 64}},
                                       {{8, 8}, {8, 8}, {8, 8}, {8, 8}}};
    const uint8_t* kbec = Find(d, size, "KBEC");
    const uint8_t* rahc = Find(d, size, "RAHC");
    const uint8_t* ttlp = Find(d, size, "TTLP");
    if (!kbec || !rahc || !ttlp) return false;
    const uint8_t* tiles = rahc + 8 + Le(rahc + 28, 4);
    const uint32_t tile_bytes = Le(rahc + 24, 4);
    const uint8_t* colours = ttlp + 8 + Le(ttlp + 20, 4);
    if (tiles + tile_bytes > d + size || colours > d + size) return false;
    const int count = int(Le(kbec + 8, 2));
    const bool extended = Le(kbec + 10, 2) != 0;
    const uint32_t first = Le(kbec + 12, 4), mapping = Le(kbec + 16, 4);
    const int step = mapping < 4 ? (1 << mapping) : 1;
    const int entry = extended ? 16 : 8;
    const uint8_t* entries = kbec + 8 + first;
    const uint8_t* objects = entries + entry * count;
    for (int n = 0; n < count; ++n) {
        const int nobj = int(Le(entries + entry * n, 2));
        const uint8_t* objs = objects + Le(entries + entry * n + 4, 4);
        struct Obj { int x, y, w, h, tile, bank; };
        std::vector<Obj> list;
        for (int k = 0; k < nobj; ++k) {
            const uint32_t a0 = Le(objs + 6 * k, 2), a1 = Le(objs + 6 * k + 2, 2),
                           a2 = Le(objs + 6 * k + 4, 2);
            int x = int(a1 & 511), y = int(a0 & 255);
            if (x > 255) x -= 512;
            if (y > 127) y -= 256;
            list.push_back({x, y, kSize[a0 >> 14 & 3][a1 >> 14 & 3][0],
                            kSize[a0 >> 14 & 3][a1 >> 14 & 3][1],
                            int(a2 & 0x3FF) * step, int(a2 >> 12)});
        }
        Cell cell;
        if (!list.empty()) {
            int x1 = -100000, y1 = -100000;
            cell.x0 = cell.y0 = 100000;
            for (const Obj& o : list) {
                cell.x0 = std::min(cell.x0, o.x);
                cell.y0 = std::min(cell.y0, o.y);
                x1 = std::max(x1, o.x + o.w);
                y1 = std::max(y1, o.y + o.h);
            }
            cell.w = x1 - cell.x0;
            cell.h = y1 - cell.y0;
            cell.argb.assign(size_t(cell.w) * size_t(cell.h), 0u);
            for (const Obj& o : list)
                for (int ty = 0; ty < o.h / 8; ++ty)
                    for (int tx = 0; tx < o.w / 8; ++tx) {
                        const uint32_t base = 32u * uint32_t(o.tile + ty * (o.w / 8) + tx);
                        for (int i = 0; i < 64; ++i) {
                            const uint32_t at = base + uint32_t(i / 2);
                            const uint8_t b = at < tile_bytes ? tiles[at] : 0;
                            const int v = (i & 1) ? b >> 4 : b & 15;
                            if (!v) continue;
                            const uint32_t c = Le(colours + 32 * o.bank + 2 * v, 2);
                            const uint32_t r = (c & 31) * 255 / 31, g = (c >> 5 & 31) * 255 / 31,
                                           bl = (c >> 10 & 31) * 255 / 31;
                            cell.argb[size_t(o.y - cell.y0 + ty * 8 + i / 8) * size_t(cell.w) +
                                      size_t(o.x - cell.x0 + tx * 8 + i % 8)] =
                                0xFF000000u | r << 16 | g << 8 | bl;
                        }
                    }
        }
        out->push_back(std::move(cell));
    }
    return true;
}

void LoadBook(Book& b) {
    const uint8_t* d = nullptr;
    uint32_t size = 0;
    if (!nds_io_cartridge_file(kBookFile, &d, &size) || size < 64) return;
    std::vector<Cell> cells;
    const uint8_t* knba = Find(d, size, "KNBA");
    if (!knba || !DecodeCells(d, size, &cells)) return;
    const uint8_t* k = knba + 8;
    const int nseq = int(Le(k, 2));
    if (kBookSequence >= nseq) return;
    const uint32_t seq_at = Le(k + 4, 4), frame_at = Le(k + 8, 4), data_at = Le(k + 12, 4);
    const uint8_t* seq = k + seq_at + 16 * kBookSequence;
    const uint32_t count = Le(seq, 4), start = Le(seq + 12, 4) / 8;
    struct Step { int cell, ms; };
    std::vector<Step> steps;
    int x0 = 100000, y0 = 100000, x1 = -100000, y1 = -100000;
    for (uint32_t j = start; j < start + count; ++j) {
        const uint8_t* f = k + frame_at + 8 * j;
        const size_t cell = Le(k + data_at + Le(f, 4), 2);
        if (cell >= cells.size() || cells[cell].argb.empty()) return;
        steps.push_back({int(cell), int(Le(f + 4, 2)) * 1000 / 60});
        // The box of the pixels that show (a cell has clear padding), over all
        // the frames, so the picture is centred and does not jump.
        const Cell& c = cells[cell];
        for (int y = 0; y < c.h; ++y)
            for (int x = 0; x < c.w; ++x)
                if (c.argb[size_t(y) * size_t(c.w) + size_t(x)]) {
                    x0 = std::min(x0, c.x0 + x);
                    y0 = std::min(y0, c.y0 + y);
                    x1 = std::max(x1, c.x0 + x + 1);
                    y1 = std::max(y1, c.y0 + y + 1);
                }
    }
    if (steps.empty()) return;
    for (const Step& st : steps) {
        const Cell& c = cells[size_t(st.cell)];
        NdsCloseFrame frame;
        frame.ms = st.ms;
        for (int y = 0; y < c.h; ++y)
            for (int x = 0; x < c.w;) {
                const uint32_t colour = c.argb[size_t(y) * size_t(c.w) + size_t(x)];
                int run = 1;
                while (x + run < c.w &&
                       c.argb[size_t(y) * size_t(c.w) + size_t(x + run)] == colour)
                    ++run;
                if (colour) frame.rects.push_back({c.x0 - x0 + x, c.y0 - y0 + y, run, 1, colour});
                x += run;
            }
        b.frames.push_back(std::move(frame));
    }
    b.w = x1 - x0;
    b.h = y1 - y0;
    // Centre on the book, the pixels every frame has, and not on the quill that
    // swings out of one side: the canvas grows to be symmetric about it.
    std::vector<int> hits(size_t(b.w) * size_t(b.h), 0);
    for (const NdsCloseFrame& f : b.frames)
        for (const NdsClosePromptRect& r : f.rects)
            for (int x = r.x; x < r.x + r.w; ++x) ++hits[size_t(r.y) * size_t(b.w) + size_t(x)];
    int lo = b.w, hi = -1;
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x)
            if (hits[size_t(y) * size_t(b.w) + size_t(x)] == int(b.frames.size())) {
                lo = std::min(lo, x);
                hi = std::max(hi, x + 1);
            }
    if (hi > lo) {
        const int mid2 = lo + hi;  // twice the book's centre
        const int half = std::max(mid2, 2 * b.w - mid2);  // twice the half width
        const int shift = half / 2 + half % 2 - mid2 / 2;  // book centre -> canvas centre
        for (NdsCloseFrame& f : b.frames)
            for (NdsClosePromptRect& r : f.rects) r.x += shift;
        b.w = 2 * ((half + 1) / 2);
    }
}

// The book, decoded once whichever thread asks first (the frontend's prompter
// or the CPU thread's autosave).
const Book& book() {
    static Book b;
    static std::once_flag once;
    std::call_once(once, [] { LoadBook(b); });
    return b;
}

// ---- Autosave (Quality of life > Autosave) ----------------------------------

constexpr const char* kAutosaveChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kAutosave = {
    "autosave",
    "Autosave",
    "Makes a quick save in the background after a battle, when the story "
    "or a quest moves on and on entering another area.",
    0, 1, 1,
    kAutosaveChoices, sizeof(kAutosaveChoices) / sizeof(kAutosaveChoices[0]),
    nullptr,
    0,
};

const int kAutosaveId = nds_title_setting_register(&kAutosave);

// When one is due, in emulated frames (59.8261 a second) since the last save:
// back in the field after a battle (any battle takes longer than this), or on
// a map of its own after a change of map, but not every time a house is
// walked in and out of. A step of the story or of a quest is due however recent
// the save.
constexpr uint64_t kAfterBattleFrames = 10u * 60u;
constexpr uint64_t kAfterMapFrames = 60u * 60u;
// And only once the field has been calm (see Autosave) for this long, so a
// battle's or a door's own events are over, and none starts right away.
constexpr int kCalmFrames = 60;

// The current map (as dq9::InGrotto reads it) and DQ9's multiplayer
// (battle_multipliers.cpp's kComm: nonzero while it is on).
constexpr uint32_t kMap = 0x020FB3F0u;
constexpr uint32_t kComm = 0x020FEFECu;
constexpr uint32_t kHosting = 5u;  // kComm's value with the portal open
constexpr uint32_t kJoining = 6u;  // and from joining a host on
constexpr uint32_t kPlayerIndex = 0x021015A0u;  // u16, 0 for the host

// The story's place (shared_story.cpp): five lines of 28 bytes, each starting
// with its chapter, step and sub-step, a byte each.
constexpr uint32_t kStoryLines = 0x02108844u;
constexpr uint32_t kStoryLineBytes = 28u;
using StoryPlace = std::array<uint8_t, 5 * 3>;

StoryPlace ReadStoryPlace() {
    StoryPlace place;
    for (uint32_t i = 0; i < place.size(); ++i)
        place[i] = bus_read_u8(kStoryLines + i / 3u * kStoryLineBytes + i % 3u);
    return place;
}

// The quests' states, 4 bits each from the low half of the first byte on: bits
// 0-1 are 2 for one accepted and 3 for one completed (the others, heard of and
// downloaded, do not count).
constexpr uint32_t kQuestStates = kStoryLines + 716u;
constexpr uint32_t kQuestCount = 204u;
using QuestStates = std::array<uint8_t, kQuestCount / 2u>;

QuestStates ReadQuestStates() {
    QuestStates states;
    for (uint32_t i = 0; i < states.size(); ++i) states[i] = bus_read_u8(kQuestStates + i);
    return states;
}

// Whether a quest was accepted or completed between the two.
bool QuestMovedOn(const QuestStates& before, const QuestStates& now) {
    if (before == now) return false;
    for (uint32_t n = 0; n < kQuestCount; ++n) {
        const uint32_t shift = n % 2u * 4u;
        const uint32_t was = before[n / 2u] >> shift & 3u, is = now[n / 2u] >> shift & 3u;
        if (is != was && is >= 2u) return true;
    }
    return false;
}

// ---- Time since the last save ------------------------------------------------

// The emulated VBlank of the last save, or of the start of the game when there
// has been none since (the title resets it as long as it shows): CPU thread.
// The frames since then, for the frontend's prompter.
uint64_t g_saved_at = 0;
std::atomic<uint64_t> g_unsaved{0};

// The prompt's text, UTF-8 as the runner draws it (Japanese is Shift JIS in
// the table, its glyphs are ja_font.cpp's).
std::string Text(const char* text, uint32_t language) {
    return language == 6u ? dq9::SjisToUtf8(std::string(text)) : std::string(text);
}

// `value` in decimal, full-width digits in Japanese like the text around it.
std::string Number(uint64_t value, uint32_t language) {
    const std::string digits = std::to_string(value);
    if (language != 6u) return digits;
    std::string out;
    for (const char c : digits)
        out += dq9::CodePointToUtf8(0xFF10u + static_cast<uint32_t>(c - '0'));
    return out;
}

// `frames` as the prompt shows it: "1 h 5 min", "3 min 12 s", "40 s".
std::string Duration(uint64_t frames, uint32_t language) {
    const uint64_t seconds = frames * 10000u / 598261u;
    const uint64_t h = seconds / 3600u, m = seconds / 60u % 60u, s = seconds % 60u;
    std::string text = Text(
        dq9::Tr("close", h ? "time_hm" : m ? "time_ms" : "time_s", language), language);
    auto put = [&text, language](const char* field, uint64_t value) {
        const size_t at = text.find(field);
        if (at != std::string::npos) text.replace(at, std::strlen(field), Number(value, language));
    };
    put("{h}", h);
    put("{m}", m);
    put("{s}", s);
    return text;
}

// `out` with its "{}" replaced by `value`.
std::string Fill(std::string out, const std::string& value) {
    const size_t at = out.find("{}");
    if (at != std::string::npos) out.replace(at, 2, value);
    return out;
}

// ---- The close prompt -----------------------------------------------------

// The game is running and the overworld is idle (nothing of it open), each a
// sample of one frame: written by the CPU thread (Dq9CloseGuard), read by the
// frontend's prompter.
struct Sample {
    std::atomic<bool> running{false};
    std::atomic<bool> idle{false};
    std::atomic<bool> guest{false};  // in another player's world
    std::atomic<bool> power_off{false};  // the church's "turn the power OFF"
    std::atomic<bool> debug{false};  // started from the debug menu
};

Sample& sample() {
    static Sample s;
    return s;
}

// The quick saves asked for: the close prompt's (seen by the CPU thread,
// which performs it and says when, once it can call into the game; see
// Dq9CloseGuard) and the autosave's (asked for by the CPU thread itself).
std::atomic<bool> g_save_requested{false};
bool g_autosave_requested = false;

constexpr bool kQuickSaveWired = true;

// In another player's world, or on the way there: the story in memory is, or is
// about to be, the host's.
bool Guest() {
    const uint32_t session = bus_read_u32(kComm);
    return session != 0u && (session == kJoining || bus_read_u16(kPlayerIndex) != 0u);
}

// Whether the multiplayer, if it is on, lets the game be saved: for the host
// with the portal open, and for a guest once it has joined. Not in between,
// with part of the host's story in memory.
bool SessionSaves() {
    const uint32_t session = bus_read_u32(kComm);
    if (session == 0u) return true;
    return Guest() ? dq9::VisitJoined() : session == kHosting;
}

// The arguments after the buffer of a step of the save (kSaveStep): what is
// saved, and whether as a quick save. Alone or hosting, the game's quick save:
// the world is the player's own. A guest's has to leave out the host's story,
// map and place, so it is the save the game itself makes for guests at a church
// or an inn: all that is the guest's own, its story with what it keeps of the
// visit (shared_story.cpp), and its own world to go on in, where leaving the
// host's leads. It writes both banks, and the one leaving reads the story from
// (0x020ABD30) is the first: a quick save, in the second alone, would be missed.
struct SaveKind {
    uint32_t flags = 0u;
    uint32_t quick = 1u;
};

SaveKind KindOfSave(bool guest) {
    SaveKind kind;
    if (guest) {
        kind.flags = 0x14u;
        kind.quick = 0u;
    }
    return kind;
}

// The task that takes a guest home (field + 15136, 0x021ACDF4; +2 is set while
// it is queued). It fades out and leaves the world (0x021C37A4), which ends the
// multiplayer and reads the guest's story from the save; only then does the
// field load the guest's own map.
constexpr uint32_t kLeaveTask = 15136u;
constexpr uint64_t kHomeFrames = 3u * 60u;  // more than that load takes to start

// Whether a guest is on the way home. A save then would be read half made, or
// have the guest's story with the host's map and place: it waits. CPU thread.
bool GoingHome() {
    static bool was_guest = false;
    static uint64_t left_at = 0;
    static bool left = false;
    const uint64_t now = nds_event_counts().vblank9;
    const bool guest = Guest();
    if (was_guest && !guest) {
        left = true;
        left_at = now;
    }
    was_guest = guest;
    // A savestate can take the count back.
    if (left && (now < left_at || now - left_at >= kHomeFrames)) left = false;
    if (left) return true;
    if (!guest || !dq9::FieldLoaded()) return false;
    const uint32_t field = dq9::FieldObject();
    if (!field) return false;
    const uint32_t task = bus_read_u32(field + kLeaveTask);
    return task >= 0x02000000u && task + 3u <= 0x02400000u &&
           bus_read_u8(task + 2u) != 0u;
}

// Anywhere in the overworld: the field itself running, with no title, battle,
// movie or opening over it. Menus, boxes and the party's own movement do not
// matter -- the game's quick save is itself offered from the camp menu. Not in
// a game started from the debug menu.
bool OverworldIdle() {
    if (!SessionSaves() || Dq9DebugSession()) return false;
    if (!dq9::GameModeRunning()) return false;
    if (dq9::TitleScreen()) return false;
    if (dq9::InBattle() || dq9::BattleTask() != 0) return false;
    if (dq9::MoviePlaying()) return false;
    if (dq9::NewGameOpening()) return false;
    return dq9::FieldLoaded();
}

// The prompt the frontend draws, from the last sample: what is lost either
// way (the play since the last save), and in the overworld whether a quick
// save can be made first.
bool Dq9ClosePrompt(NdsClosePrompt* prompt) {
    const Sample& s = sample();
    if (!s.running.load(std::memory_order_acquire)) return false;
    if (s.power_off.load(std::memory_order_acquire)) return false;
    if (s.debug.load(std::memory_order_acquire)) return false;

    const uint32_t language = dq9::TextLanguage();
    const std::string unsaved =
        Duration(g_unsaved.load(std::memory_order_acquire), language);
    prompt->confirm = Text(dq9::Tr("close", "quit", language), language);
    prompt->cancel = Text(dq9::Tr("close", "keep_playing", language), language);
    prompt->saving = Text(dq9::Tr("close", "saving", language), language);
    const Book& b = book();
    if (!b.frames.empty()) {
        prompt->frames = b.frames;
        prompt->frame_w = b.w;
        prompt->frame_h = b.h;
        prompt->frame_scale = kBookScale;
    }
    prompt->lines.push_back(Fill(Text(dq9::Tr("close", "lost", language), language), unsaved));

    const bool idle = s.idle.load(std::memory_order_acquire);
    if (!idle || !kQuickSaveWired) {
        prompt->offer_save = false;
        return true;
    }
    // A quick save, so the game can be resumed later.
    prompt->offer_save = true;
    prompt->save = Text(dq9::Tr("close", "quick_save", language), language);
    prompt->again.push_back(Fill(Text(dq9::Tr("close", "sure", language), language), unsaved));
    const char* resume = s.guest.load(std::memory_order_acquire) ? "resume_own_world"
                                                                 : "resume_later";
    prompt->lines.push_back(Text(dq9::Tr("close", resume, language), language));
    return true;
}

// The question before a savestate slot is loaded (its F key).
bool Dq9LoadPrompt(unsigned slot, NdsClosePrompt* prompt) {
    const uint32_t language = dq9::TextLanguage();
    prompt->lines.push_back(
        Fill(Text(dq9::Tr("close", "load_ask", language), language),
             Number(slot, language)));
    prompt->confirm = Text(dq9::Tr("close", "load", language), language);
    prompt->cancel = Text(dq9::Tr("close", "keep_playing", language), language);
    return true;
}

// The frontend asks for a quick save before closing: the CPU thread sees it and
// performs it at its own next safe frame.
void Dq9CloseSave() { g_save_requested.store(true, std::memory_order_release); }

// ---- The quick save, on the CPU thread --------------------------------------

// Its progress: nothing, waiting for its state block, or stepping. One runs
// at a time, the close prompt's or the autosave's (`g_run_for_close`). The
// game reads and writes the backup asynchronously and the steps only poll
// it; here those transfers are done at once (Dq9BackupRead/Write), so the
// save is over in a few field passes. Until then the save pauses one of the
// field's event queues (flag 0x10 of the field object), but not the one
// battles start from: a save made in a battle resumes on the battle's map with
// no battle and no way out, so none starts in one (Dq9CloseSavePlan), and its
// image is built in the pass it starts in.
enum class SaveRun { Idle, Allocating, Stepping, StepQueued };
SaveRun g_run = SaveRun::Idle;
bool g_run_for_close = false;
uint32_t g_state_block = 0;
SaveKind g_save_kind;  // the same from its first step to its last

void SaveDone() {
    g_run = SaveRun::Idle;
    g_state_block = 0;
    if (g_run_for_close) {
        nds_close_prompt_ready();
    } else {
        nds_save_badge_hide();
        std::fprintf(stderr, "[autosave] done\n");
    }
}

// The autosave's badge: the book at its own size.
NdsSaveBadge BadgeLook() {
    NdsSaveBadge look;
    const Book& b = book();
    look.frames = b.frames;
    look.frame_w = b.w;
    look.frame_h = b.h;
    look.frame_scale = 1;
    return look;
}

// What makes an autosave due, followed every frame (Dq9CloseGuard).
struct Watch {
    bool battle = false;  // in one the last frame
    int map = -1;         // the map of the last field frame
    int world = 0;        // whose story was in it (StoryWorld)
    StoryPlace story{};   // the story's place in it
    QuestStates quests{}; // and the quests' states
    bool due = false;
    int calm = 0;         // frames in a row the field has been calm
};
Watch g_watch;

// Whose story and quests are in the game: 0 the player's own, 1 the host's, 2
// the host's with the guest's own quests, which moves the guest's own on.
int StoryWorld() {
    if (!Guest()) return 0;
    return dq9::VisitShares() ? 2 : 1;
}

// The save asked for cannot be made any more, a battle or a visit to another
// player having started since: the close prompt asks again without it, the
// autosave waits for its end.
void SaveRefused() {
    std::fprintf(stderr, "[%s] no save in a battle or while joining\n",
                 g_run_for_close ? "close" : "autosave");
    g_run = SaveRun::Idle;
    g_state_block = 0;
    if (g_run_for_close) {
        nds_close_prompt_save_refused();
    } else {
        nds_save_badge_hide();
        g_watch.due = true;
    }
}

// Due after a battle, a step of the story or of a quest or a change of map, and
// asked for once the field has been calm for a while: the overworld idle
// (OverworldIdle), with no event running and no message box up, no guest on the
// way home, and no save or close prompt already going.
void Autosave(bool title, bool box_up, uint64_t unsaved) {
    Watch& w = g_watch;
    if (title || nds_title_setting_value(kAutosaveId) == 0) {
        w = Watch{};
        return;
    }
    const bool battle = dq9::InBattle();
    if (battle) {
        w.battle = true;
    } else if (w.battle) {
        w.battle = false;
        if (unsaved >= kAfterBattleFrames) w.due = true;
    }
    if (!battle && dq9::FieldLoaded()) {
        const int map = static_cast<int>(bus_read_u16(kMap));
        if (w.map >= 0 && map != w.map && unsaved >= kAfterMapFrames) w.due = true;
        const int world = StoryWorld();
        const StoryPlace story = ReadStoryPlace();
        const QuestStates quests = ReadQuestStates();
        if (w.map >= 0) {
            if (world != w.world) {
                // Another story, not a step of one. Back from a visit, what it
                // gave the player's own is only in memory.
                if (world == 0) w.due = true;
            } else if (world != 1 &&
                       (story != w.story || QuestMovedOn(w.quests, quests))) {
                w.due = true;
            }
        }
        w.world = world;
        w.story = story;
        w.quests = quests;
        w.map = map;
    }
    const bool going_home = GoingHome();
    const bool calm = !battle && OverworldIdle() && !dq9::FieldCutscene() &&
                      !box_up && !FileLoadsPending() && !going_home &&
                      g_run == SaveRun::Idle && !g_autosave_requested &&
                      !nds_close_prompt_active();
    w.calm = calm ? std::min(w.calm + 1, kCalmFrames) : 0;
    if (!w.due || w.calm < kCalmFrames) return;
    w.due = false;
    g_autosave_requested = true;
    std::fprintf(stderr, "[autosave] %llu s since the last save, saving\n",
                 static_cast<unsigned long long>(unsaved * 10000u / 598261u));
}

const bool kRegistered = (nds_close_prompt_set(&Dq9ClosePrompt),
                          nds_close_prompt_set_save(&Dq9CloseSave),
                          nds_close_prompt_set_load(&Dq9LoadPrompt), true);

}  // namespace

// For the camp menu's Quick Save (quick_save.cpp): whether files are still
// loading, whether the multiplayer allows a save, whether that is a guest's,
// what a step of a save is given, and the book and quill while it saves.
bool Dq9FileLoadsPending() { return FileLoadsPending(); }
bool Dq9SessionSaves() { return SessionSaves(); }
bool Dq9SavingAsGuest() { return Guest(); }
void Dq9SaveKind(bool guest, uint32_t* flags, uint32_t* quick) {
    const SaveKind kind = KindOfSave(guest);
    *flags = kind.flags;
    *quick = kind.quick;
}
void Dq9QuickSaveBadge(bool show) {
    if (show) nds_save_badge_show(BadgeLook());
    else nds_save_badge_hide();
}

void Dq9FieldCallsDrop();    // language.cpp
bool Dq9PowerOffScreenUp();  // quit_to_title.cpp

// Every frame's guest state (the pad update's hook, mouse_menus.cpp, with
// whether a message box is up), for the prompter above and the autosave.
void Dq9CloseGuard(bool box_up) {
    dq9::SampleBattle();
    const bool running = dq9::GameModeRunning();
    const bool title = !running || dq9::TitleScreen();
    const uint64_t now = nds_event_counts().vblank9;
    // The game starts when the title is gone; a savestate can take the count
    // back before the last save.
    if (title || now < g_saved_at) g_saved_at = now;
    const uint64_t unsaved = now - g_saved_at;
    g_unsaved.store(unsaved, std::memory_order_release);
    sample().running.store(running, std::memory_order_release);
    sample().power_off.store(Dq9PowerOffScreenUp(), std::memory_order_release);
    sample().debug.store(Dq9DebugSession(), std::memory_order_release);
    sample().guest.store(Guest(), std::memory_order_release);
    const bool idle = OverworldIdle();
    const bool was_idle = sample().idle.exchange(idle, std::memory_order_acq_rel);
    // A battle started behind the prompt: its save is no longer offered.
    if (was_idle && !idle) nds_close_prompt_withdraw_save();

    // Back on the title with a save half done (quit to title): its calls are
    // dropped, so none runs on in the next game.
    if (title && g_run != SaveRun::Idle) {
        Dq9FieldCallsDrop();
        std::fprintf(stderr, "[autosave] save given up on the title\n");
        SaveDone();
    }
    Autosave(title, box_up, unsaved);
}

// 0x020A9EC8, at its entry: a save builds its image, the game as it is now.
NDS_TITLE_HOOK void Dq9SaveBuilt() {
    g_saved_at = nds_event_counts().vblank9;
    g_unsaved.store(0, std::memory_order_release);
}

// The backup's card lock: its byte is 0 while a job holds it (0x02075920,
// 0x02075ADC), 1 once 0x02075CC8 has released it.
constexpr uint32_t kBackupIdle = 0x02108DFCu;

// 0x020758B4, the backup jobs' callback, as a job ends: while a quick save
// waits for the next field pass to poll its job, the lock is released right
// away (the jump to 0x02075CC8), so a file the field loads meanwhile does not
// wait on it forever. Not while a step runs: a job the step waits for itself
// releases its lock there.
NDS_TITLE_HOOK bool Dq9BackupJobDone() {
    return g_run == SaveRun::Stepping && bus_read_u8(kBackupIdle) == 0u;
}

// 0x02075CC8, at its entry: a lock already released is not released again
// (the save's poll after the callback above), which would free someone
// else's hold on the card.
NDS_TITLE_HOOK bool Dq9BackupRelease() { return bus_read_u8(kBackupIdle) != 0u; }

// The backup functions' state (kBackupIdle's block): the image a save builds
// in RAM at +4 (nonzero while 0x020A9EC8 runs, when they copy into it rather
// than touch the card), and the card's presence flag they also check.
constexpr uint32_t kBackupImage = 0x02108E00u;
constexpr uint32_t kCardPresent = 0x020F0DC8u;

// True when a read or write of the backup is done here on the save memory,
// to the card itself: whenever no other job holds the card, and always during
// a step of the quick save. The game's callers either wait for the transfer
// or poll it done and release the lock, which a finished one satisfies.
bool NativeBackupAccess(uint32_t offset, uint32_t size, const uint8_t** save) {
    if (g_run != SaveRun::StepQueued && bus_read_u8(kBackupIdle) == 0u) return false;
    if (bus_read_u32(kBackupImage) != 0u || bus_read_u8(kCardPresent) == 0u) return false;
    uint32_t total = 0;
    bool dirty = false;
    if (!nds_io_cartridge_save_snapshot(save, &total, &dirty)) return false;
    return offset <= total && size <= total - offset;
}

// 0x02075920 (r0 = offset, r1 = destination, r2 = size): those reads of
// the backup, copied at once; r0 = 1, as for a job started or done.
NDS_TITLE_HOOK bool Dq9BackupRead(uint32_t* r0, uint32_t* r1, uint32_t* r2) {
    const uint8_t* save = nullptr;
    if (!NativeBackupAccess(*r0, *r2, &save)) return false;
    for (uint32_t i = 0; i < *r2; ++i) bus_write_u8(*r1 + i, save[*r0 + i]);
    *r0 = 1u;
    return true;
}

// 0x02075ADC (r0 = offset, r1 = source, r2 = size): those writes,
// the same way, handed to the save file right away. In a game started from
// the debug menu the writes to the card are dropped, as if done.
NDS_TITLE_HOOK bool Dq9BackupWrite(uint32_t* r0, uint32_t* r1, uint32_t* r2) {
    if (Dq9DebugSession() && bus_read_u32(kBackupImage) == 0u) {
        *r0 = 1u;
        return true;
    }
    const uint8_t* save = nullptr;
    if (!NativeBackupAccess(*r0, *r2, &save)) return false;
    std::vector<uint8_t> data(*r2);
    for (uint32_t i = 0; i < *r2; ++i) data[i] = bus_read_u8(*r1 + i);
    nds_io_cartridge_save_patch(*r0, data.data(), *r2);
    nds_io_cartridge_save_commit();
    *r0 = 1u;
    return true;
}

// The card library's common data (0x020D05FC's literal): bit 4 of its word
// 69 is set while a backup job runs (0x020CFFAC).
constexpr uint32_t kCardCommon = 0x021118E0u;
constexpr uint32_t kBackupRelease = 0x02075CC8u;

// A step can return with its job already over: the card thread ran it to the
// end inside the step, when the callback above leaves the lock alone. The
// lock is then still held, and a file the field loads before the next pass
// waits for it forever (leaving a town for a grotto's map did). True when
// that happened, and the lock is to be released right after the step.
bool BackupDoneButLocked() {
    return bus_read_u8(kBackupIdle) == 0u &&
           (bus_read_u32(kCardCommon + 69u * 4u) & 4u) == 0u;
}

// Queues a step of the save. The one after the first, which builds the image,
// follows in the same pass: nothing of the field runs between the check for a
// battle and the image.
void QueueSaveStep() {
    const uint8_t before = bus_read_u8(g_state_block);
    g_run = SaveRun::StepQueued;
    if (before == 0u) g_save_kind = KindOfSave(Guest());
    Dq9FieldCall(kSaveStep,
                 {g_state_block, kSaveBuffer, g_save_kind.flags, g_save_kind.quick},
                 [before](uint32_t finished) {
                     if (finished == 1u) {
                         Dq9FieldCall(kHeapFree, {kHeap, g_state_block},
                                      [](uint32_t) { SaveDone(); });
                         return;
                     }
                     g_run = SaveRun::Stepping;
                     if (BackupDoneButLocked()) Dq9FieldCall(kBackupRelease, {}, nullptr);
                     if (before == 0u && bus_read_u8(g_state_block) == 1u) QueueSaveStep();
                 });
}

// Once per field pass, on the CPU thread (language.cpp's driver): the quick
// save asked for, by the prompt or the autosave, a step of the game's own code
// at a time.
void Dq9CloseSavePlan() {
    switch (g_run) {
        case SaveRun::Idle: {
            const bool close = g_save_requested.exchange(false, std::memory_order_acq_rel);
            if (!close && !g_autosave_requested) return;
            g_autosave_requested = false;
            g_run_for_close = close;
            if (!OverworldIdle()) {
                SaveRefused();
                return;
            }
            if (!close) nds_save_badge_show(BadgeLook());
            g_run = SaveRun::Allocating;
            Dq9FieldCall(kHeapAlloc, {kHeap, 8u}, [](uint32_t block) {
                if (block == 0) {
                    SaveDone();
                    return;
                }
                g_state_block = block;
                bus_write_u32(block, 0u);
                bus_write_u32(block + 4u, 0u);
                g_run = SaveRun::Stepping;
            });
            break;
        }
        case SaveRun::Stepping:
            // The first step only out of battle, and once no file is loading
            // (kFileManager) and a guest who is leaving is home.
            if (bus_read_u8(g_state_block) == 0u) {
                if (!OverworldIdle()) {
                    g_run = SaveRun::Allocating;  // until the block is freed
                    Dq9FieldCall(kHeapFree, {kHeap, g_state_block},
                                 [](uint32_t) { SaveRefused(); });
                    return;
                }
                if (GoingHome() || FileLoadsPending()) return;
            }
            QueueSaveStep();
            break;
        default:
            break;
    }
}

