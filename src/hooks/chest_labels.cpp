// Grotto chest contents (Quality of life > Chest contents, [title]
// chest_contents in settings.toml, off by default): over each closed chest of
// a grotto floor, the name of what it holds now.
//
// The map object keeps the floor's chests (+1143 their number, +1148 the
// objects, 36 bytes each) and, for a grotto, a table of what each one holds
// (+10020, 20 bytes each). The game draws lots for the whole table each time
// it loads the floor (0x0201AFE0), from the seconds since the field started
// and the grotto's seed: on arriving, and again when a menu that took the
// map's place closes, such as the Battle Records. Opening a chest gives what
// the table says. So the table is read on every pass, and a label changes
// with it.
//
// The labels are untextured quads in the field's pixel-space pass
// (0x021960B8), which draws the message window and the icons over world
// points: they follow the 3D's resolution, the widened view and the screen
// layouts as those do. See config/hooks/dq9_arm9_ov017.toml.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "chat_overlay.h"
#include "chest_labels.h"
#include "dq9_scene.h"
#include "dq9_text.h"
#include "gpu3d.h"
#include "grotto_draw.h"
#include "lang.h"
#include "monster_report.h"
#include "sjis.h"
#include "title_hooks.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kChestContents = {
    "chest_contents",
    "Chest contents",
    "Shows above each closed grotto chest what it holds.",
    0, 1, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    0,
};

const int kChestContentsId = nds_title_setting_register(&kChestContents);

// ---- What the chests hold --------------------------------------------------

constexpr uint32_t kMap = 0x020FB3F0u;  // 0x02012FF4
constexpr uint32_t kMapChestCount = 1143u;
constexpr uint32_t kMapChests = 1148u;
constexpr uint32_t kMapContents = 10020u;
constexpr uint32_t kChestSize = 36u;
constexpr uint32_t kChestState = 22u;  // 1 closed
constexpr uint32_t kChestKind = 23u;   // 2 a grotto's
constexpr uint32_t kChestIndex = 28u;  // in the table
constexpr uint32_t kEntrySize = 20u;
constexpr uint32_t kEntryValue = 2u;
constexpr uint32_t kEntryBits = 4u;    // bits 2-3: a Dq9ChestHolds
constexpr uint32_t kMaxChests = 32u;

bool InMainRam(uint32_t at, uint32_t size) {
    return at >= 0x02000000u && at < 0x02400000u && size <= 0x02400000u - at;
}

// Game text as UTF-8. Of Japanese with its reading, [kanji/kana], the kanji.
std::string Utf8(const std::string& raw) {
    if (!dq9::report::IsJapanese(raw)) return dq9::report::Name(raw);
    const std::string text = dq9::SjisToUtf8(raw);
    std::string out;
    bool reading = false;
    for (const char c : text) {
        if (c == '/') reading = true;
        else if (c == ']') reading = false;
        else if (c != '[' && !reading) out += c;
    }
    return out;
}

// English names are in lower case.
std::string Capitalised(std::string text) {
    if (text.empty()) return text;
    const auto a = static_cast<uint8_t>(text[0]);
    if (a >= 'a' && a <= 'z') {
        text[0] = static_cast<char>(a - 0x20);
    } else if (a == 0xC3u && text.size() > 1) {  // U+00E0 to U+00FE
        const auto b = static_cast<uint8_t>(text[1]);
        if (b >= 0xA0u && b <= 0xBEu && b != 0xB7u) text[1] = static_cast<char>(b - 0x20);
    }
    return text;
}

// The game's tables of names in one language.
struct Names {
    uint32_t language = 0;
    dq9::report::Nat items, monsters;

    void Load(uint32_t wanted) {
        if (language == wanted) return;
        language = wanted;
        // The Japanese release's are all the same.
        static constexpr const char* kCodes[] = {"en", "fr", "de", "it", "es"};
        const std::string code = kCodes[wanted >= 1 && wanted <= 5 ? wanted - 1 : 0];
        Table("data/prm/itemname.gp2", "itemname_" + code + ".nat", &items);
        Table("data/prm/mon_data.gp2", "mon_data_" + code + ".nat", &monsters);
    }

    static void Table(const char* path, const std::string& member, dq9::report::Nat* out) {
        *out = {};
        l5::Archive archive;
        if (!dq9::report::CardFile(path, &archive.data) || !l5::ReadGpc2(&archive) ||
            !dq9::report::ArchiveNat(archive, member, out))
            *out = {};
    }
};

std::string ContentsText(uint32_t holds, uint32_t value, uint32_t language) {
    static Names names;
    if (holds == kChestGold) {
        std::string text = Utf8(dq9::Tr("grotto_chests", "gold", language));
        const size_t at = text.find("{}");
        if (at != std::string::npos) text.replace(at, 2, std::to_string(value));
        return text;
    }
    names.Load(language);
    // An item: {name, plural, flags, id}; a monster: {name, model, u16 id}.
    const bool item = holds == kChestItem;
    const dq9::report::Nat& table = item ? names.items : names.monsters;
    const uint8_t* record = table.Find(item ? 12 : 8, value, item ? 16 : 12);
    return record ? Capitalised(Utf8(table.Raw(l5::U32(record)))) : std::string();
}

// ---- Labels ----------------------------------------------------------------

struct Rect {
    int x, y, w, h;
};
struct Label {
    std::vector<Rect> rects;  // the letters, in font pixels
    int width = 0, height = 0;
};

constexpr int kPad = 2;
// A vertex coordinate has 9 bits and a sign.
constexpr int kMaxWidth = 511;

Label MakeLabel(const std::string& text) {
    struct Glyph {
        uint32_t rows[kNdsWideGlyphHeight] = {};  // bit n = column n
        bool wide = false;
    };
    std::vector<Glyph> glyphs;
    bool any_wide = false;
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<uint8_t>(text[i]);
        const size_t size = lead < 0x80u ? 1 : lead < 0xE0u ? 2 : lead < 0xF0u ? 3 : 4;
        uint32_t cp = size == 1 ? lead : lead & (0xFFu >> (size + 1));
        for (size_t k = 1; k < size && i + k < text.size(); ++k)
            cp = cp << 6 | (static_cast<uint8_t>(text[i + k]) & 0x3Fu);
        i += size;
        Glyph g;
        uint16_t wide[kNdsWideGlyphHeight] = {};
        if (nds_chat_wide_glyph(cp, wide)) {
            std::copy(std::begin(wide), std::end(wide), g.rows);
            g.wide = any_wide = true;
        } else {
            uint8_t rows[8] = {};
            nds_chat_glyph(cp, rows);
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 5; ++x)
                    if (rows[y] & (0x10u >> x)) g.rows[y] |= 1u << x;
        }
        glyphs.push_back(g);
    }

    Label label;
    label.height = 2 * kPad + (any_wide ? kNdsWideGlyphHeight : 8);
    int left = kPad;
    for (const Glyph& g : glyphs) {
        const int cell = (g.wide ? 2 : 1) * kNdsChatCellWidth;
        if (left + cell + kPad > kMaxWidth) break;
        // Letters of both sizes stand on about the same line.
        const int top = kPad + (any_wide && !g.wide ? 3 : 0);
        // Runs of pixels, each as many rows down as it repeats.
        uint32_t rows[kNdsWideGlyphHeight];
        std::copy(std::begin(g.rows), std::end(g.rows), rows);
        for (int y = 0; y < kNdsWideGlyphHeight; ++y) {
            for (int x = 0; rows[y] >> x;) {
                if (!(rows[y] >> x & 1u)) {
                    ++x;
                    continue;
                }
                int w = 1;
                while (rows[y] >> (x + w) & 1u) ++w;
                const uint32_t run = ((1u << w) - 1u) << x;
                int h = 1;
                while (y + h < kNdsWideGlyphHeight && (rows[y + h] & run) == run) {
                    rows[y + h] &= ~run;
                    ++h;
                }
                label.rects.push_back({left + x, top + y, w, h});
                x += w;
            }
        }
        left += cell;
    }
    label.width = left - 1 + kPad;
    return label;
}

const Label& LabelFor(uint32_t holds, uint32_t value, uint32_t language) {
    static std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Label> made;
    const auto key = std::make_tuple(holds, value, language);
    auto it = made.find(key);
    if (it == made.end()) {
        const std::string text = ContentsText(holds, value, language);
        it = made.emplace(key, text.empty() ? Label{} : MakeLabel(text)).first;
    }
    return it->second;
}

// ---- Drawing ---------------------------------------------------------------

constexpr int32_t kOne = 0x1000;  // fx32 1.0

constexpr uint32_t kMtxPush = 0x04000444u;
constexpr uint32_t kMtxPop = 0x04000448u;
constexpr uint32_t kMtxScale = 0x0400046Cu;
constexpr uint32_t kMtxTrans = 0x04000470u;
constexpr uint32_t kColor = 0x04000480u;
constexpr uint32_t kVtx10 = 0x04000490u;
constexpr uint32_t kPolygonAttr = 0x040004A4u;
constexpr uint32_t kTexImageParam = 0x040004A8u;
constexpr uint32_t kBeginVtxs = 0x04000500u;
constexpr uint32_t kEndVtxs = 0x04000504u;
constexpr uint32_t kGxStat = 0x04000600u;
constexpr uint32_t kGxStatBusy = 1u << 27;

// The pass's near plane is z = 1024, where the message window is.
constexpr int32_t kPlateDepth = 1000;

// Both faces, no light. The letters are all but opaque: the engine marks the
// edges of opaque polygons, which would recolour strokes this thin. They
// write their depth (bit 11), so a plate drawn after them stays behind.
constexpr uint32_t kLetterAttr = 0x3E0008C0u | 30u << 16;
constexpr uint32_t kPlateAttr = 0x3D0000C0u | 18u << 16;

constexpr uint32_t Rgb(uint32_t r, uint32_t g, uint32_t b) { return r | g << 5 | b << 10; }

void Gx(uint32_t port, int32_t value) {
    nds_gpu3d_write(port, static_cast<uint32_t>(value), 4u);
}

void Quad(const Rect& r, int depth) {
    const auto vertex = [depth](int x, int y) {
        Gx(kVtx10, (x & 0x3FF) | (y & 0x3FF) << 10 | (depth & 0x3FF) << 20);
    };
    vertex(r.x, r.y);
    vertex(r.x, r.y + r.h);
    vertex(r.x + r.w, r.y + r.h);
    vertex(r.x + r.w, r.y);
}

// The raster's grid, which the letters keep to: a font pixel is `dot` of its
// pixels both ways, so every stroke is as thick as the others.
struct Grid {
    double x, y;       // raster pixels to a DS pixel
    double left, top;  // the raster's corner, in DS pixels
    int dot;

    Grid() {
        nds_gpu3d_raster_scale(&x, &y);
        left = (256 - nds_title_wide_width()) / 2.0;
        top = (192 - nds_title_wide_height()) / 2.0;
        dot = std::max(1, static_cast<int>(std::lround(dq9::UiScale() * y)));
    }
    // The engine rounds positions down to 1/16 of a pixel: half of that more
    // keeps an edge within reach of its raster line.
    static int32_t Snap(double v, double corner, double scale) {
        const double at = std::round((v - corner) * scale) / scale + corner;
        return static_cast<int32_t>(std::lround((at + 1.0 / 32) * kOne));
    }
};

// (x, y): the middle of its lower edge.
void Draw(const Label& label, uint32_t color, double x, double y, const Grid& grid) {
    const double across = grid.dot / grid.x, down = grid.dot / grid.y;
    Gx(kMtxPush, 0);
    Gx(kMtxTrans, Grid::Snap(x - label.width * across / 2, grid.left, grid.x));
    Gx(kMtxTrans, Grid::Snap(y - label.height * down, grid.top, grid.y));
    Gx(kMtxTrans, kPlateDepth * kOne);
    // A vertex unit is 1/64.
    Gx(kMtxScale, static_cast<int32_t>(std::lround(across * 64 * kOne)));
    Gx(kMtxScale, static_cast<int32_t>(std::lround(down * 64 * kOne)));
    Gx(kMtxScale, 64 * kOne);
    Gx(kTexImageParam, 0);
    Gx(kPolygonAttr, static_cast<int32_t>(kPlateAttr));
    Gx(kBeginVtxs, 1);
    Gx(kColor, static_cast<int32_t>(Rgb(1, 1, 4)));
    Quad({0, 0, label.width, label.height}, 0);
    Gx(kEndVtxs, 0);
    Gx(kPolygonAttr, static_cast<int32_t>(kLetterAttr));
    Gx(kBeginVtxs, 1);
    Gx(kColor, static_cast<int32_t>(color));
    for (const Rect& r : label.rects) Quad(r, 4);
    Gx(kEndVtxs, 0);
    Gx(kMtxPop, 1);
}

// The scene's camera and projection as the game's own world-to-screen
// (0x020B6D20) takes them.
struct Projector {
    double cam[12], proj[16];
    int x1, y1, x2, y2;

    Projector() {
        constexpr uint32_t kProjection = 0x0210A018u, kCamera = 0x0210A05Cu,
                           kViewport = 0x0210A0B0u;
        for (uint32_t i = 0; i < 12; ++i) cam[i] = Fixed(kCamera + 4 * i);
        for (uint32_t i = 0; i < 16; ++i) proj[i] = Fixed(kProjection + 4 * i);
        const uint32_t vp = bus_read_u32(kViewport);
        x1 = static_cast<int>(vp & 0xFFu);
        y1 = static_cast<int>(vp >> 8 & 0xFFu);
        x2 = static_cast<int>(vp >> 16 & 0xFFu);
        y2 = static_cast<int>(vp >> 24);
    }
    static double Fixed(uint32_t at) {
        return static_cast<int32_t>(bus_read_u32(at)) / 4096.0;
    }
    // False behind the camera.
    bool Project(const double p[3], double* sx, double* sy) const {
        double v[3], clip[4];
        for (int c = 0; c < 3; ++c)
            v[c] = p[0] * cam[c] + p[1] * cam[3 + c] + p[2] * cam[6 + c] + cam[9 + c];
        for (int c = 0; c < 4; ++c)
            clip[c] = v[0] * proj[c] + v[1] * proj[4 + c] + v[2] * proj[8 + c] + proj[12 + c];
        if (clip[3] <= 0.0) return false;
        *sx = x1 + (clip[0] / clip[3] + 1.0) * 0.5 * (x2 - x1);
        *sy = 191 - y1 - (clip[1] / clip[3] + 1.0) * 0.5 * (y2 - y1);
        return true;
    }
};

// The character the player leads: ctx + 14716 its number, ctx + 8 the actors.
uint32_t Hero() {
    constexpr uint32_t kCtx = 0x020F33D8u;
    const uint32_t id = bus_read_u8(kCtx + 14716u);
    const uint32_t actor = id < 233u ? bus_read_u32(kCtx + 8u + 4u * id) : 0u;
    return InMainRam(actor, 0x70u) ? actor : 0u;
}

struct Shown {
    const Label* label;
    uint32_t holds;
    double x, y, distance;
};

std::vector<Shown> ChestsInView(double scale) {
    std::vector<Shown> out;
    std::vector<Dq9GrottoChest> chests;
    const uint32_t hero = Hero();
    if (!hero || !Dq9ReadGrottoChests(&chests)) return out;
    constexpr uint32_t kActorPos = 0x44u, kActorHeight = 0x68u;
    const double hx = Projector::Fixed(hero + kActorPos);
    const double hz = Projector::Fixed(hero + kActorPos + 8u);
    // A label stands a little over the lid, which comes up to the hero's chest.
    const double height = std::clamp(Projector::Fixed(hero + kActorHeight), 0.5, 4.0);
    // The game draws the tiles (8 units) about two away from the party.
    constexpr double kReach = 3 * 8.0;
    const bool whole = Dq9WholeGrottoes();
    const double side = (nds_title_wide_width() - 256) / 2.0;
    const double above = (nds_title_wide_height() - 192) / 2.0;
    const uint32_t language = dq9::TextLanguage();
    const Projector projector;
    for (const Dq9GrottoChest& chest : chests) {
        if (!chest.closed || chest.holds == kChestNothing) continue;
        double p[3] = {Projector::Fixed(chest.object), Projector::Fixed(chest.object + 4u),
                       Projector::Fixed(chest.object + 8u)};
        const double dx = p[0] - hx, dz = p[2] - hz;
        if (!whole && (std::abs(dx) > kReach || std::abs(dz) > kReach)) continue;
        p[1] += height;
        Shown s{};
        if (!projector.Project(p, &s.x, &s.y)) continue;
        s.label = &LabelFor(chest.holds, chest.value, language);
        if (s.label->rects.empty()) continue;
        const double half = s.label->width * scale / 2;
        if (s.x + half < -side || s.x - half > 256 + side || s.y < -above ||
            s.y - s.label->height * scale > 192 + above)
            continue;
        s.holds = chest.holds;
        s.distance = std::hypot(dx, dz);
        out.push_back(s);
    }
    return out;
}

}  // namespace

bool Dq9ChestContents() { return nds_title_setting_value(kChestContentsId) != 0; }

bool Dq9ReadGrottoChests(std::vector<Dq9GrottoChest>* out) {
    out->clear();
    const uint32_t count = bus_read_u8(kMap + kMapChestCount);
    if (count == 0) return true;
    const uint32_t chests = bus_read_u32(kMap + kMapChests);
    const uint32_t table = bus_read_u32(kMap + kMapContents);
    if (count > kMaxChests || !InMainRam(chests, count * kChestSize) ||
        !InMainRam(table, count * kEntrySize))
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t chest = chests + i * kChestSize;
        // The game numbers them as it makes them (0x0201AFE0).
        if (bus_read_u8(chest + kChestKind) != 2u || bus_read_u16(chest + kChestIndex) != i)
            return false;
        const uint32_t entry = table + i * kEntrySize;
        out->push_back({chest, bus_read_u8(chest + kChestState) == 1u,
                        static_cast<uint32_t>(bus_read_u16(entry + kEntryBits)) >> 2 & 3u,
                        bus_read_u16(entry + kEntryValue)});
    }
    return true;
}

// At 0x02196190, with the field's pixel-space projection set and nothing of
// that pass drawn yet.
NDS_TITLE_HOOK void Dq9ChestLabels() {
    if (!Dq9ChestContents()) return;
    if (!dq9::InGrotto() || dq9::BattleTask() != 0 || dq9::FieldCutscene()) return;
    // Not behind a message window.
    constexpr uint32_t kOwner = 0x020421BCu, kManager = 28u, kMessageShown = 0x998u;
    const uint32_t owner = bus_read_u32(kOwner);
    const uint32_t manager = owner ? bus_read_u32(owner + kManager) : 0u;
    if (manager && bus_read_u32(manager + kMessageShown) != 0) return;
    // A label is hundreds of commands: only to an engine that takes them all
    // at once.
    if (!nds_gpu3d_instant_geometry() || nds_gxfifo_stalled() ||
        (nds_gpu3d_read(kGxStat, 4u) & kGxStatBusy) != 0u)
        return;

    const Grid grid;
    std::vector<Shown> shown = ChestsInView(grid.dot / grid.y);
    // The nearest ones, the DS having room for some 2000 polygons.
    constexpr size_t kMost = 6;
    std::sort(shown.begin(), shown.end(),
              [](const Shown& a, const Shown& b) { return a.distance < b.distance; });
    if (shown.size() > kMost) shown.resize(kMost);
    for (const Shown& s : shown) {
        const uint32_t color = s.holds == kChestGold      ? Rgb(31, 27, 8)
                               : s.holds == kChestMonster ? Rgb(31, 12, 12)
                                                     : Rgb(31, 31, 31);
        Draw(*s.label, color, s.x, s.y, grid);
    }
}
