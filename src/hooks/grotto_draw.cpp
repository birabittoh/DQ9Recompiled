// Whole grottoes (Quality of life > Whole grottoes, [title] whole_grottoes
// in settings.toml, off by default): a grotto floor is a grid of up to 16x16 tiles (the field's
// tile array, field+0x420, 72 bytes a tile, built once for the whole floor
// at 0x02019738, one shared model per tile kind), but the field draws only
// the tiles round the party, five columns by four rows (nine by six in
// fire grottoes), so the rest of the floor pops in and out as it walks.
// These hooks draw the whole grid every frame, and in fire grottoes the
// lava round its edges too. See config/hooks/dq9_arm9.toml for the guest
// code. That is far more ARM9 work per pass than the game's budget, so
// frame_rate.cpp doubles the emulated ARM9 clock in grottoes while it is on.
//
// The game sends the matrices and a box test for each tile and waits for the
// geometry engine to answer, on screen or not. Here the same box is tested
// natively first: a tile off screen costs no guest work at all, and one on
// screen is drawn without the guest's test.
#include "grotto_draw.h"

#include <algorithm>
#include <cstdint>

#include "gpu3d.h"
#include "title_hooks.h"
#include "title_settings.h"

namespace {

constexpr const char* kChoices[] = {"Off", "On"};

constexpr NdsTitleSetting kWholeGrottoes = {
    "whole_grottoes",
    "Whole grottoes",
    "Draws a whole grotto floor at once, not just the part round the "
    "party. Needs more CPU.",
    0, 1, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    0,
};

const int kWholeGrottoesId = nds_title_setting_register(&kWholeGrottoes);

constexpr uint32_t kGrid = 16;     // tiles a side of the field's tile array
constexpr int32_t kLavaBorder = 4; // lava tiles past an edge (fire grottoes)

// The floor's height in tiles (10 to 16; the width, field+0x2644, is at
// sp+0 below).
constexpr uint32_t kFloorHeight = 0x2648;

// 0x02016884's frame: sp+0 the floor width, sp+0xC the first column of the
// tile loop, sp+0x14 (free after the tile loop) the floor height for the
// lava loops.
constexpr uint32_t kSpWidth = 0x00;
constexpr uint32_t kSpFirstColumn = 0x0C;
constexpr uint32_t kSpHeight = 0x14;
constexpr uint32_t kSpLavaColumn = 0x18;

int32_t StackWord(uint32_t sp, uint32_t offset) {
    return static_cast<int32_t>(bus_read_u32(sp + offset));
}

// NNS_G3dGlb, the matrices 0x020B3824 sends before each model: the
// projection (4x4), the camera (4x3), the object's rotation (3x3),
// translation and scale. The engine applies them in the reverse order.
constexpr uint32_t kGlb = 0x0210A010u;
constexpr uint32_t kGlbProjection = kGlb + 0x08u;
constexpr uint32_t kGlbCamera = kGlb + 0x4Cu;
constexpr uint32_t kGlbRotation = kGlb + 0xBCu;
constexpr uint32_t kGlbTranslation = kGlb + 0xE0u;
constexpr uint32_t kGlbScale = kGlb + 0xECu;
constexpr uint32_t kGlbFlags = kGlb + 0xFCu;
// Cached inverses: 0xA4 cleared by the translation and rotation setters
// (0x020B3860, 0x02016D9C), 3 by the send (0x020B3824).
constexpr uint32_t kGlbStale = 0xA7u;

// A tile: its rotation and translation.
constexpr uint32_t kTileRotation = 0x14u;
constexpr uint32_t kTileTranslation = 0x3Cu;
constexpr uint32_t kTileSize = 8u * 4096u;  // 20.12

// A render object's model resource, and in it the bounding box (six s16: the
// corner, then the size) and its scale.
constexpr uint32_t kObjectModel = 0x54u;
constexpr uint32_t kModelBox = 0x2Cu;
constexpr uint32_t kModelBoxScale = 0x38u;

double Fixed(uint32_t address) {
    return static_cast<int32_t>(bus_read_u32(address)) / 4096.0;
}

void CopyWords(uint32_t to, uint32_t from, uint32_t words) {
    for (uint32_t i = 0u; i < words; ++i)
        bus_write_u32(to + i * 4u, bus_read_u32(from + i * 4u));
}

// v = v * the 4x3 matrix at `matrix` (rows of three, the last one added).
void Transform43(double v[3], uint32_t matrix) {
    double out[3];
    for (uint32_t c = 0u; c < 3u; ++c) {
        out[c] = Fixed(matrix + (9u + c) * 4u);
        for (uint32_t r = 0u; r < 3u; ++r)
            out[c] += v[r] * Fixed(matrix + (r * 3u + c) * 4u);
    }
    std::copy(out, out + 3, v);
}

// The guest's own test (0x0207E98C) of a render object's box, with the
// matrices now in NNS_G3dGlb: false when all of it is past one side of the
// view. The runner widens the view the engine clips to by the raster's size
// (GPU3D::BoxTest); taking that whether or not it applies, and a small
// margin for rounding, can only keep more.
bool BoxOnScreen(uint32_t object) {
    const uint32_t model = bus_read_u32(object + kObjectModel);
    if (model == 0u) return true;
    const double scale = Fixed(model + kModelBoxScale);
    double low[3], high[3];
    for (uint32_t i = 0u; i < 3u; ++i) {
        const auto part = [&](uint32_t n) {
            return static_cast<int16_t>(
                       bus_read_u16(model + kModelBox + n * 2u)) / 4096.0;
        };
        const double object_scale = scale * Fixed(kGlbScale + i * 4u);
        low[i] = part(i) * object_scale;
        high[i] = (part(i) + part(i + 3u)) * object_scale;
    }
    const double wide = std::max(1.0, nds_gpu3d_output_width() / 256.0);
    const double tall = std::max(1.0, nds_gpu3d_output_height() / 192.0);
    unsigned outside = 0x3Fu;  // sides every corner so far is past
    for (unsigned corner = 0u; corner < 8u && outside != 0u; ++corner) {
        double v[3];
        for (unsigned i = 0u; i < 3u; ++i)
            v[i] = (corner >> i) & 1u ? high[i] : low[i];
        Transform43(v, kGlbRotation);  // the translation follows it
        Transform43(v, kGlbCamera);
        double clip[4];
        for (uint32_t c = 0u; c < 4u; ++c) {
            clip[c] = Fixed(kGlbProjection + (12u + c) * 4u);
            for (uint32_t r = 0u; r < 3u; ++r)
                clip[c] += v[r] * Fixed(kGlbProjection + (r * 4u + c) * 4u);
        }
        const double limit = clip[3] + 0.0625;
        unsigned past = 0u;
        if (clip[0] > limit * wide) past |= 1u;
        if (clip[0] < -limit * wide) past |= 2u;
        if (clip[1] > limit * tall) past |= 4u;
        if (clip[1] < -limit * tall) past |= 8u;
        if (clip[2] > limit) past |= 16u;
        if (clip[2] < -limit) past |= 32u;
        outside &= past;
    }
    return outside == 0u;
}

void ClearInverses() {
    bus_write_u32(kGlbFlags, bus_read_u32(kGlbFlags) & ~kGlbStale);
}

}  // namespace

bool Dq9WholeGrottoes() {
    return nds_title_setting_value(kWholeGrottoesId) != 0;
}

// At 0x020169B4, with the tile loop's bounds set: rows r9..r7, columns
// [sp+0xC]..r6. Every tile instead.
NDS_TITLE_HOOK void Dq9GrottoDrawAll(uint32_t* r6, uint32_t* r7, uint32_t* r9,
                                     uint32_t* sp) {
    if (!Dq9WholeGrottoes()) return;
    *r9 = 0;
    *r7 = kGrid;
    *r6 = kGrid;
    bus_write_u32(*sp + kSpFirstColumn, 0);
}

// At 0x02016B1C, fire grottoes only (r10 = the field): keeps the floor
// height for the lava loops (with the setting off too, so the hooks below
// read it whatever the setting does mid-pass) and always runs the top
// edge's.
NDS_TITLE_HOOK bool Dq9GrottoLavaTop(uint32_t* r10, uint32_t* sp) {
    bus_write_u32(*sp + kSpHeight, bus_read_u32(*r10 + kFloorHeight));
    return Dq9WholeGrottoes();
}

// At 0x02016B34: the top edge's rows r8..r5 (drawn while negative), columns
// [sp+0x18]..r11. The four rows above the floor, its whole width and four
// tiles past each side.
NDS_TITLE_HOOK void Dq9GrottoLavaTopBounds(uint32_t* r8, uint32_t* r11,
                                           uint32_t* sp) {
    if (!Dq9WholeGrottoes()) return;
    const int32_t width = StackWord(*sp, kSpWidth);
    *r8 = static_cast<uint32_t>(-kLavaBorder);
    bus_write_u32(*sp + kSpLavaColumn, static_cast<uint32_t>(-kLavaBorder));
    *r11 = static_cast<uint32_t>(width + kLavaBorder);
}

// At 0x02016BD0 and 0x02016C88: always run the left and right edges' loops.
NDS_TITLE_HOOK bool Dq9GrottoLavaEdge() { return Dq9WholeGrottoes(); }

// At 0x02016BE4: the left edge's rows r8..r5, columns r11..r4 (drawn while
// negative). Every row of the floor and one past it, as the game does with
// the party on its last row.
NDS_TITLE_HOOK void Dq9GrottoLavaLeftBounds(uint32_t* r5, uint32_t* r8,
                                            uint32_t* r11, uint32_t* sp) {
    if (!Dq9WholeGrottoes()) return;
    *r8 = 0;
    *r5 = static_cast<uint32_t>(StackWord(*sp, kSpHeight) + 1);
    *r11 = static_cast<uint32_t>(-kLavaBorder);
}

// At 0x02016C9C: the right edge's rows r9..r7, columns r4..r5 (drawn from
// the floor width on).
NDS_TITLE_HOOK void Dq9GrottoLavaRightBounds(uint32_t* r5, uint32_t* r7,
                                             uint32_t* r9, uint32_t* sp) {
    if (!Dq9WholeGrottoes()) return;
    *r9 = 0;
    *r7 = static_cast<uint32_t>(StackWord(*sp, kSpHeight) + 1);
    *r5 = static_cast<uint32_t>(StackWord(*sp, kSpWidth) + kLavaBorder);
}

// At 0x02016A28, a tile about to be drawn (r8 = its render object, [sp+4] =
// the tile): true skips it when it is off screen. The matrices stay in
// NNS_G3dGlb as if it had been drawn, since the lava takes the last tile's
// rotation. Not in environment 4, which draws a second model with the tile:
// each is tested at its own call below.
NDS_TITLE_HOOK bool Dq9GrottoTileCull(uint32_t* r8, uint32_t* sp) {
    if (!Dq9WholeGrottoes()) return false;
    constexpr uint32_t kSpTile = 0x04, kSpEnvironment = 0x10;
    if (bus_read_u32(*sp + kSpEnvironment) == 4u) return false;
    const uint32_t tile = bus_read_u32(*sp + kSpTile);
    CopyWords(kGlbRotation, tile + kTileRotation, 9u);
    CopyWords(kGlbTranslation, tile + kTileTranslation, 3u);
    ClearInverses();
    return !BoxOnScreen(*r8);
}

// At 0x02016B48, 0x02016BF8 and 0x02016CB4, a lava tile about to be drawn at
// a column and row (r6 = its render object): true skips it when it is off
// screen.
NDS_TITLE_HOOK bool Dq9GrottoLavaCull(uint32_t* column, uint32_t* row,
                                      uint32_t* r6) {
    if (!Dq9WholeGrottoes()) return false;
    bus_write_u32(kGlbTranslation, *column * kTileSize);
    bus_write_u32(kGlbTranslation + 4u, 0u);
    bus_write_u32(kGlbTranslation + 8u, *row * kTileSize);
    ClearInverses();
    return !BoxOnScreen(*r6);
}

// At the calls of 0x0207E88C(object = r0, box test = r1) that draw the tiles
// and the lava: true skips a model that is off screen, and one on screen is
// drawn without the guest's box test.
NDS_TITLE_HOOK bool Dq9GrottoModelDraw(uint32_t* r0, uint32_t* r1) {
    if (!Dq9WholeGrottoes()) return false;
    if (!BoxOnScreen(*r0)) return true;
    *r1 = 0u;
    return false;
}
