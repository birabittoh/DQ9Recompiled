// UI size: shows DQ9's windows (message boxes, menus) at a fixed size in
// window points instead of stretching them with the screen, so a big window
// shows more of the scene around them (Game > UI size, [title] ui_size in
// settings.toml). See config/hooks/dq9_arm9.toml for the guest code.
//
// The size is a multiple of the DS screen: at "2x" the UI is as big as in a
// 384-point-tall window (the default 2x window), whatever the window size.
// The scale k is (192 * n) / the main screen's height in window points, and
// never above 1: a window smaller than that shows the UI as on the DS.
// Everything scales about the screen centre (DS x 128, y 96), so the layout
// between the windows stays as on the DS and the UI stays in the middle of
// the scene; only the battle's plain text keeps near the bottom edge.
// What is drawn here with the 3D engine gets the window's resolution, not the
// 3D's (nds_gpu3d_ui_layer).
// "Scale with window" turns it off. The netplay chat overlay
// (chat_overlay.h) takes the same scale.
//
// DQ9 draws its windows in two ways, handled separately below:
//   * 3D: the message manager in 3D mode draws its window with the 3D
//     engine, in a pixel-space pass (field and battle).
//   * 2D: the message manager in 2D mode and the camp menu draw into the
//     main engine's text BGs.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "chat_overlay.h"
#include "gpu2d.h"
#include "gpu3d.h"
#include "title_hooks.h"
#include "title_settings.h"

#include "dq9_scene.h"

namespace {

// Auto is the last value so the saved 0..4 keep their meaning.
constexpr int kAuto = 5;
constexpr const char* kChoices[] = {"Scale with window", "1x", "2x", "3x",
                                    "4x", "Auto"};

constexpr NdsTitleSetting kUiSize = {
    "ui_size",
    "UI size",
    "Shows the text boxes and menus at a fixed size, as big as on a screen "
    "this many times the original screen, so a big window shows more of the "
    "scene around them. Scale with window stretches them with the screen, as "
    "in the original game. Auto follows the window: half its height, never "
    "under 2x or over 4x. The 3D text boxes shrink only with a 3D resolution "
    "above 1x.",
    0, 5, 1,
    kChoices, sizeof(kChoices) / sizeof(kChoices[0]), nullptr,
    kAuto,
};

const int kUiSizeId = nds_title_setting_register(&kUiSize);

// The scale about the screen centre: 1 = unchanged.
double UiScale() {
    const int multiple = nds_title_setting_value(kUiSizeId);
    if (multiple <= 0) return 1.0;
    const int points = nds_title_display_height();
    double reference = 192.0 * multiple;
    if (multiple == kAuto) {
        // Half the window's height, within 2x..4x of the DS screen.
        reference = points / 2.0;
        if (reference < 192.0 * 2) reference = 192.0 * 2;
        if (reference > 192.0 * 4) reference = 192.0 * 4;
    }
    if (points <= reference) return 1.0;
    return reference / static_cast<double>(points);
}

}  // namespace

double dq9::UiScale() { return ::UiScale(); }

namespace {

// The netplay chat drawn over the game follows the same size.
const bool kChatScale = (nds_chat_overlay_set_scale_source(&UiScale), true);

constexpr int kAnchorX = 128;
constexpr int kAnchorY = 96;

// Full-screen pages (dq9::FullScreenPage) are left as on the DS: there is
// no window to keep small. Splitting their BG1 wallpaper off would shrink it
// alone and cover the 3D blended over it, and Stella's 3D speech box would
// leave her behind.
using dq9::FullScreenPage;

// Only in the game proper (field, battle, camp menu, a new game's prologue).
// The boot sequence and the title menu draw their art on the same BGs and
// are left as on the DS. dq9::GameModeRunning tells the game's main loop
// modes from the boot and title screens' (mode 6). Overlay 17 itself is
// already loaded on the title, so it cannot tell them apart.
//
// Continue sets mode 0 at once, but the title's fade-out still runs from
// overlay 4 after that, so the game also needs the title's overlay 4 gone
// (dq9::TitleScreen). Overlay 4 alone does not tell: grottoes load it in
// the same slot too, from the field.
bool InGame() {
    return dq9::GameModeRunning() && !dq9::TitleScreen() && !FullScreenPage();
}

}  // namespace

// ---- 3D message window -----------------------------------------------------
// The field (and battle) draw sets an orthographic projection of the DS
// screen (G3_OrthoW 0..256 x 0..192, near -1024, far 1024) and then
// 0x020444F0 draws the message manager. Every piece of the window (the
// frame's border cells, the dark background, each glyph, the inline choice
// list) pushes the position matrix, translates to its pixel position at
// z = 1024 (the near plane) and pops it again, so all of it is relative to
// the position matrix current when the manager is drawn.
//
// Dq9TextBoxBegin pushes that matrix and multiplies the scale about the
// centre into it, Dq9TextBoxEnd pops it. Only the message window shrinks:
// fades, HUD sprites and emotion balloons in the same pass are drawn outside
// that call. Two limits:
//   * Only while the 3D renders above 1x. The game's own geometry changes, so
//     the native image shrinks too, and at 1x (or with HD off) a 4K window
//     would show a box of a few dozen DS pixels.
//   * Never below 1 / the 3D resolution scale, so a glyph's 16 texels still
//     cover at least 16 raster pixels and the text stays sharp. With a low 3D
//     resolution in a big window the box stops shrinking there.
// Neither the second limit nor the blur of a low 3D resolution applies while
// the presenter draws what is marked as UI (MarkUi: these windows, the field's
// icons and Menu button, the stylus arrow) at the window's own resolution.
// The CPU composite (shown while the runtime menu is open, for example)
// draws the same geometry at 1x, so there the shrunk box is blurry.
//
// The push and pop are sent whatever the setting, so they always pair up
// even when the setting or the window changes between the two hooks; the
// pair alone leaves the image unchanged. Nested pairs (a choice list drawn
// by the message window) scale only once.
//
// These hooks write GX matrix commands (0x04000444 and on). That is what the
// game itself does around each piece of the window, through the same FIFO;
// the hooks add a few commands a frame.
namespace {

constexpr int32_t kOne = 0x1000;  // fx32 1.0

// GX matrix ports.
constexpr uint32_t kMtxMode = 0x04000440;
constexpr uint32_t kMtxPush = 0x04000444;
constexpr uint32_t kMtxPop = 0x04000448;
constexpr uint32_t kMtxScale = 0x0400046C;
constexpr uint32_t kMtxTrans = 0x04000470;

// The scale of the 3D windows and icons, fx32 (kOne = unchanged).
int32_t TextBoxScale() {
    const int raster = nds_gpu3d_internal_scale();
    // On the title (its prompts, the adventure log delete confirmation
    // among them, use the 3D window too) the UI stays as on the DS, like the
    // 2D layers below.
    if (raster <= 1 || !InGame()) return kOne;
    int32_t k = static_cast<int32_t>(UiScale() * kOne + 0.5);
    if (!nds_gpu3d_ui_layer()) {
        const int32_t sharp = (kOne + raster - 1) / raster;
        if (k < sharp) k = sharp;
    }
    return k < kOne ? k : kOne;
}

// Marks what is drawn from here on as UI, or ends that. The pairs nest.
int g_mark_depth = 0;
void MarkUi(bool on) {
    if (!on && g_mark_depth == 0) return;
    g_mark_depth += on ? 1 : -1;
    if (g_mark_depth == (on ? 1 : 0))
        bus_write_u32(kMtxMode, on ? kNdsGpu3dUiBegin : kNdsGpu3dUiEnd);
}

// Multiplies the scale about the centre into the current position matrix.
void ScaleAboutCentre(int32_t k) {
    if (k >= kOne) return;
    // p' = a + k (p - a): translate by a (1 - k), then scale by k.
    bus_write_u32(kMtxTrans, static_cast<uint32_t>(kAnchorX * (kOne - k)));
    bus_write_u32(kMtxTrans, static_cast<uint32_t>(kAnchorY * (kOne - k)));
    bus_write_u32(kMtxTrans, 0);
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(kOne));
}

// Multiplies the scale about (ax, ay), in fx32 pixels, into the current
// position matrix: p' = b + k (p - b), so a point at b stays on it.
void ScaleAboutPoint(int32_t ax, int32_t ay, int32_t k) {
    if (k >= kOne) return;
    bus_write_u32(kMtxTrans, static_cast<uint32_t>(
                                 static_cast<int64_t>(ax) * (kOne - k) / kOne));
    bus_write_u32(kMtxTrans, static_cast<uint32_t>(
                                 static_cast<int64_t>(ay) * (kOne - k) / kOne));
    bus_write_u32(kMtxTrans, 0);
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(kOne));
}

// How many wrapped draws are open. The message window's draw 0x02066D00
// draws its own choice list through 0x0205C97C (0x02066EA0 ->
// 0x02044540), which is wrapped too: only the outermost one scales, or the
// list would shrink twice.
int g_wrap_depth = 0;
// The outermost one's scale.
int32_t g_wrap_scale = kOne;

// The battle's messages ("A group of ... appears!") are plain text with no
// box: 0x021DD8A8 (the opening one) and 0x02092E1C clear the manager's box
// flag and move the text down to the rect (2, 146, 252, 74). Not in a view
// taller than wide, where the commands screen stands at the bottom.
bool BattleCaption(uint32_t manager) {
    return dq9::InBattle() && dq9::PlainMessage(manager) &&
           nds_title_wide_height() <= nds_title_wide_width();
}

}  // namespace

// Before each `bl 0x02066D00` in 0x020444F0 (r4 = message manager): push the
// position matrix and scale the window about the centre, or a battle's plain
// text about a point near the bottom edge, so it stays under the monsters
// with some room below it.
// manager is null for a choice window drawn on its own.
NDS_TITLE_HOOK void Dq9TextBoxBegin(uint32_t* manager) {
    constexpr int kCaptionY = 176;
    bus_write_u32(kMtxPush, 0);
    if (g_wrap_depth++ != 0) return;
    g_wrap_scale = TextBoxScale();
    MarkUi(true);
    if (manager && BattleCaption(*manager))
        ScaleAboutPoint(kAnchorX * kOne, kCaptionY * kOne, g_wrap_scale);
    else
        ScaleAboutCentre(g_wrap_scale);
}

// The interaction prompt: the icon shown when the player can talk to an NPC
// or check an object. ov17 0x0219B33C keeps the best target's icon index at
// field+0x36B5, and 0x0219AD84 (same pixel-space pass, right after the
// message window) draws that icon sprite (field + 0x2B90 + 0x88 * index):
// 0x0219AA7C projects the target point to the screen, stores the sprite's
// position (+0x1C / +0x20, fx32 pixels) as that point minus (12, 24) px,
// then the draw pushes the matrix (0x0219B084), steps the animation
// (0x0204725C), draws (0x020473D8, which translates to the sprite's position
// and scales relative to the current matrix) and pops (0x0219B0A0). The
// hook, at the animation step, scales the pushed matrix about the icon's
// own anchor point: the projected point the game placed it on (r0 = the
// sprite), so the shrunk icon stays over the object; scaling about the
// screen centre (as the message window does) would pull it towards the hero
// in the middle of the screen. The game's own pop undoes the scale.
NDS_TITLE_HOOK void Dq9InteractPrompt(uint32_t* sprite) {
    const int32_t ax =
        static_cast<int32_t>(bus_read_u32(*sprite + 0x1C)) + (12 << 12);
    const int32_t ay =
        static_cast<int32_t>(bus_read_u32(*sprite + 0x20)) + (24 << 12);
    ScaleAboutPoint(ax, ay, TextBoxScale());
}

// The prompt's touch area (ov17 0x0219AA7C) is tested against the icon's
// unscaled rect, but the icon is drawn shrunk about its anchor point: the
// touch (field walk: read 1:1) is mapped back, p -> b + (p - b) / k, about
// that same point b (the rect's top-left, r3 and [sp], plus (12, 24) px), so
// the area matches what is drawn.
NDS_TITLE_HOOK void Dq9InteractPromptTouch(uint32_t* x, uint32_t* y,
                                           uint32_t* left, uint32_t* sp) {
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    const int anchorX = static_cast<int32_t>(*left) + 12;
    const int anchorY = static_cast<int32_t>(bus_read_u32(*sp)) + 24;
    auto unscale = [k](uint32_t* v, int anchor) {
        const int64_t d = static_cast<int32_t>(*v) - anchor;
        *v = static_cast<uint32_t>(anchor + d * kOne / k);
    };
    unscale(x, anchorX);
    unscale(y, anchorY);
}

// The field's Menu button (see config/hooks/dq9_arm9_ov017.toml), a 32x32
// sprite the player can drag around. The game keeps its corner in two bytes,
// on the DS screen; its true place is kept here instead, so it can go
// anywhere on a widened view, and the bytes follow it as far as they reach.
// When they are not what was written last, the game has put the button back
// (entering the field) and its place is taken again.
//
// The map drawn over the field (dq9::FieldMapRect) takes the touches on it,
// so the button is kept off it, and inside the view. That is worked out from
// the place the player chose each time: the button moves aside when the map
// or the window changes and goes back when there is room again.
namespace {

struct ButtonPoint {
    double x, y;
};

constexpr int kMenuButtonHalf = 16;
// The furthest the game's own drag lets the corner go.
constexpr int kMenuButtonMaxX = 256 - 2 * kMenuButtonHalf;
constexpr int kMenuButtonMaxY = 192 - 2 * kMenuButtonHalf;

ButtonPoint g_button{};  // its centre, native DS pixels
int g_button_left = -1, g_button_top = -1;  // the bytes written last

// Takes the button's place from the game's bytes when the game moved it.
void SyncMenuButton(int left, int top) {
    if (left == g_button_left && top == g_button_top) return;
    g_button_left = left;
    g_button_top = top;
    g_button = {double(left + kMenuButtonHalf), double(top + kMenuButtonHalf)};
}

// Half the button's size as drawn.
double MenuButtonReach() {
    return double(kMenuButtonHalf) * TextBoxScale() / kOne;
}

// Where the button shows: its place, kept in the view and off the map.
ButtonPoint MenuButtonCentre() {
    const double reach = MenuButtonReach();
    const int width = nds_title_wide_width(), height = nds_title_wide_height();
    const double x0 = -((width - 256) / 2) + reach;
    const double y0 = -((height - 192) / 2) + reach;
    const double x1 = x0 + width - 2 * reach, y1 = y0 + height - 2 * reach;
    const ButtonPoint c{std::clamp(g_button.x, x0, x1),
                        std::clamp(g_button.y, y0, y1)};
    double mx0, my0, mx1, my1;
    if (!dq9::FieldMapRect(&mx0, &my0, &mx1, &my1)) return c;
    mx0 -= reach;
    my0 -= reach;
    mx1 += reach;
    my1 += reach;
    if (c.x <= mx0 || c.x >= mx1 || c.y <= my0 || c.y >= my1) return c;
    // Out by the nearest side of the map with room for it in the view.
    const ButtonPoint sides[] = {
        {mx0, c.y}, {mx1, c.y}, {c.x, my0}, {c.x, my1}};
    ButtonPoint best = c;
    double nearest = 1e9;
    for (const ButtonPoint& side : sides) {
        if (side.x < x0 || side.x > x1 || side.y < y0 || side.y > y1) continue;
        const double d = std::abs(side.x - c.x) + std::abs(side.y - c.y);
        if (d < nearest) {
            nearest = d;
            best = side;
        }
    }
    return best;
}

// The pen, given the guest's at these stack addresses: on a widened view the
// pointer's own point, which the guest's touch only follows (at the press,
// where it was pressed).
ButtonPoint MenuButtonPen(uint32_t x_at, uint32_t y_at, bool press) {
    int px = 0, py = 0, qx = 0, qy = 0;
    if (nds_title_touch_stick_points(&px, &py, &qx, &qy))
        return press ? ButtonPoint{double(px), double(py)}
                     : ButtonPoint{double(qx), double(qy)};
    return {double(static_cast<int32_t>(bus_read_u32(x_at))),
            double(static_cast<int32_t>(bus_read_u32(y_at)))};
}

// Answers the game's test of the pen against its own 32x32 rect: the pen
// becomes the rect's centre when it is on the button as drawn, a point off
// the screen when it is not.
void MenuButtonTouch(uint32_t x_at, uint32_t y_at, uint32_t left_at,
                     uint32_t top_at, bool press) {
    constexpr int32_t kMiss = -1000;
    const int left = bus_read_u8(left_at), top = bus_read_u8(top_at);
    SyncMenuButton(left, top);
    const ButtonPoint pen = MenuButtonPen(x_at, y_at, press);
    const ButtonPoint c = MenuButtonCentre();
    const double reach = MenuButtonReach();
    const bool hit =
        std::abs(pen.x - c.x) < reach && std::abs(pen.y - c.y) < reach;
    bus_write_u32(x_at, static_cast<uint32_t>(
                            hit ? left + kMenuButtonHalf : kMiss));
    bus_write_u32(y_at, static_cast<uint32_t>(
                            hit ? top + kMenuButtonHalf : kMiss));
}

}  // namespace

NDS_TITLE_HOOK void Dq9MenuButton(uint32_t* sprite) {
    const uint32_t x_at = *sprite + 0x1C, y_at = *sprite + 0x20;
    SyncMenuButton(static_cast<int32_t>(bus_read_u32(x_at)) >> 12,
                   static_cast<int32_t>(bus_read_u32(y_at)) >> 12);
    const ButtonPoint c = MenuButtonCentre();
    int32_t x = static_cast<int32_t>(std::lround(c.x * kOne));
    int32_t y = static_cast<int32_t>(std::lround(c.y * kOne));
    const int32_t k = TextBoxScale();
    // Whole pixels at the DS's size, as the game has it.
    if (k >= kOne) {
        x = static_cast<int32_t>(std::lround(c.x)) * kOne;
        y = static_cast<int32_t>(std::lround(c.y)) * kOne;
    }
    bus_write_u32(x_at, static_cast<uint32_t>(x - kMenuButtonHalf * kOne));
    bus_write_u32(y_at, static_cast<uint32_t>(y - kMenuButtonHalf * kOne));
    ScaleAboutPoint(x, y, k);
}

// Draws marked as UI as a whole: the field's icons in pixel space (the Menu
// button, the interaction prompt, the balloons and icons over the heroes), the
// stylus arrow and the menu scenes' sprites (the DQVC's). The end may be reached without the begin.
namespace {
bool g_ui_draw = false;
}  // namespace

NDS_TITLE_HOOK void Dq9UiDrawBegin() {
    if (g_ui_draw) return;
    g_ui_draw = true;
    MarkUi(true);
}

NDS_TITLE_HOOK void Dq9UiDrawEnd() {
    if (!g_ui_draw) return;
    g_ui_draw = false;
    MarkUi(false);
}

// The game's line of text at a place on the screen, 0x02045F4C, which the
// equipment page and others write their labels with.
NDS_TITLE_HOOK void Dq9UiTextBegin() { MarkUi(true); }
NDS_TITLE_HOOK void Dq9UiTextEnd() { MarkUi(false); }

NDS_TITLE_HOOK void Dq9MenuButtonPress(uint32_t* tops, uint32_t* lefts,
                                       uint32_t* index, uint32_t* sp) {
    MenuButtonTouch(*sp + 0x1C, *sp + 0x18, *lefts + *index, *tops + *index,
                    true);
}

NDS_TITLE_HOOK void Dq9MenuButtonHeld(uint32_t* tops, uint32_t* lefts,
                                      uint32_t* index, uint32_t* sp) {
    MenuButtonTouch(*sp + 0x14, *sp + 0x10, *lefts + *index, *tops + *index,
                    false);
}

// left, top: the bytes the game is about to store.
NDS_TITLE_HOOK void Dq9MenuButtonDrag(uint32_t* left, uint32_t* top,
                                      uint32_t* sp) {
    // Halfway to the pen, a little below and right of it, as the game does.
    const double offset = 4.0 * TextBoxScale() / kOne;
    const ButtonPoint pen = MenuButtonPen(*sp + 0x14, *sp + 0x10, false);
    const ButtonPoint c = MenuButtonCentre();
    g_button = {(c.x + pen.x + offset) / 2, (c.y + pen.y + offset) / 2};
    g_button = MenuButtonCentre();
    g_button_left = std::clamp(
        static_cast<int>(std::lround(g_button.x)) - kMenuButtonHalf, 0,
        kMenuButtonMaxX);
    g_button_top = std::clamp(
        static_cast<int>(std::lround(g_button.y)) - kMenuButtonHalf, 0,
        kMenuButtonMaxY);
    *left = static_cast<uint32_t>(g_button_left);
    *top = static_cast<uint32_t>(g_button_top);
}

// Icons the field draws over a world point (the harvest spot's sprite, among
// others): ov17 projects the point to the screen (0x0202EC94), stores the
// sprite's position minus (12, 40) px at +0x1C / +0x20 (fx32) and draws it
// with 0x020473D8, which pushes and pops by itself. Begin (before that call,
// r0 = the sprite) pushes the position matrix and scales about the sprite's
// own anchor point (+12, +40 px), so it stays on its point; End (right after)
// pops. Both are always sent, so they pair. The harvest spot's sprite is
// drawn at two sites (ov17 0x021AED10, rising, and 0x021AEDD4, its last
// frames in place), both hooked so it stays scaled until it is freed. The
// icon rising from a searched blue chest is drawn the same way by arm9
// 0x0201646C; the instruction after that call is also a branch target, so End
// only pops what Begin pushed.
namespace {
bool g_world_icon_pushed = false;
}  // namespace

NDS_TITLE_HOOK void Dq9WorldIconBegin(uint32_t* sprite) {
    bus_write_u32(kMtxPush, 0);
    g_world_icon_pushed = true;
    MarkUi(true);
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    // The stored position is the projected point minus (12, 40) px (its top
    // left corner): scale about the point itself, so the icon keeps sitting on
    // its spot instead of drifting towards its corner.
    const int64_t ax =
        static_cast<int32_t>(bus_read_u32(*sprite + 0x1C)) + (12 << 12);
    const int64_t ay =
        static_cast<int32_t>(bus_read_u32(*sprite + 0x20)) + (40 << 12);
    bus_write_u32(kMtxTrans, static_cast<uint32_t>(ax * (kOne - k) / kOne));
    bus_write_u32(kMtxTrans, static_cast<uint32_t>(ay * (kOne - k) / kOne));
    bus_write_u32(kMtxTrans, 0);
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(kOne));
}

NDS_TITLE_HOOK void Dq9WorldIconEnd() {
    if (!g_world_icon_pushed) return;
    g_world_icon_pushed = false;
    bus_write_u32(kMtxPop, 1);
    MarkUi(false);
}

namespace {
// A choice window was drawn (0x0205C97C) since the last G3_SwapBuffers, and
// at what scale.
bool g_choice_drawn = false;
int32_t g_choice_scale = kOne;
}  // namespace

// After the prologue of the choice window draw 0x0205C97C(list, ...): the
// same push and scale as Dq9TextBoxBegin. When the list is shown (list+0x233
// and +0x232, the draw's own test), its cursor, an OBJ, is drawn this frame
// too: Dq9WindowLayers then scales the OBJs with the window.
NDS_TITLE_HOOK void Dq9ChoiceWindowBegin(uint32_t* list) {
    Dq9TextBoxBegin(nullptr);
    if (bus_read_u8(*list + 0x233) != 0 && bus_read_u8(*list + 0x232) != 0) {
        g_choice_drawn = true;
        g_choice_scale = g_wrap_scale;
    }
}

// Before each `pop {r4, pc}` that follows a Dq9TextBoxBegin, and at the
// exit of the choice window draw 0x0205C97C (also wrapped).
NDS_TITLE_HOOK void Dq9TextBoxEnd() {
    bus_write_u32(kMtxPop, 1);
    if (g_wrap_depth == 0) return;
    if (--g_wrap_depth == 0) MarkUi(false);
}

// The field's stylus arrow (0x02096C48, see config/hooks/dq9_arm9.toml):
// shrunk like the 3D window, but each piece about its own anchor, so it
// still runs from the press point to the pen. Every scale is written right
// after one of the game's pushes, so the game's pops undo it.
NDS_TITLE_HOOK void Dq9StylusArrowPiece() {
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(kOne));
}

namespace {
// The arrow's length (fx32) from the pointer's own points, for the draw
// under way; 0 when it keeps the game's.
int32_t g_arrow_length = 0;
}  // namespace

// The arrow's points (pixels; y1 is the stacked fifth argument). On a
// widened view the frontend carries a press beside the DS screen inside it
// and shortens a drag that would leave it (same direction): the arrow is
// drawn between the pointer's own points instead, under the pointer.
NDS_TITLE_HOOK void Dq9StylusArrowPoints(uint32_t* x0, uint32_t* y0,
                                         uint32_t* x1, uint32_t* sp) {
    g_arrow_length = 0;
    int px = 0, py = 0, qx = 0, qy = 0;
    if (!nds_title_touch_stick_points(&px, &py, &qx, &qy)) return;
    *x0 = static_cast<uint32_t>(px);
    *y0 = static_cast<uint32_t>(py);
    *x1 = static_cast<uint32_t>(qx);
    bus_write_u32(*sp + 0xA0, static_cast<uint32_t>(qy));
    g_arrow_length = static_cast<int32_t>(
        std::lround(std::hypot(double(qx - px), double(qy - py)) * kOne));
}

// The length the game measured (at [sp], fx32) is from its own points, kept
// on the screen: the pointer's, unless the arrow is the dead zone's stub
// (r7 != 0).
NDS_TITLE_HOOK void Dq9StylusArrowTrueLength(uint32_t* stub, uint32_t* sp) {
    if (*stub != 0 || g_arrow_length <= 0) return;
    bus_write_u32(*sp, static_cast<uint32_t>(g_arrow_length));
}

// The shaft: thinner only, its length still reaches the head.
NDS_TITLE_HOOK void Dq9StylusArrowShaft() {
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    bus_write_u32(kMtxScale, static_cast<uint32_t>(k));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(kOne));
    bus_write_u32(kMtxScale, static_cast<uint32_t>(kOne));
}

// r0 = len - 5 px, the shaft's length under the head: the shrunk head
// covers only 5k px of it.
NDS_TITLE_HOOK void Dq9StylusArrowLength(uint32_t* length) {
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    *length = static_cast<uint32_t>(static_cast<int32_t>(*length) +
                                    5 * (kOne - k));
}

// r0 = the pen's distance from the press point, about to be compared with
// 8 px: dividing it by k makes the dead zone 8k px.
NDS_TITLE_HOOK void Dq9StylusDeadZone(uint32_t* distance) {
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    const int64_t d = static_cast<int32_t>(*distance);
    const int64_t scaled = d * kOne / k;
    *distance = static_cast<uint32_t>(scaled > INT32_MAX ? INT32_MAX
                                                         : scaled);
}

// r0 = 8 px, the arrow's length inside the dead zone: 8k px with it.
NDS_TITLE_HOOK void Dq9StylusArrowStub(uint32_t* length) {
    const int32_t k = TextBoxScale();
    if (k >= kOne) return;
    *length = static_cast<uint32_t>(
        static_cast<int64_t>(static_cast<int32_t>(*length)) * k / kOne);
}

// ---- 2D windows ------------------------------------------------------------
// The other windows are text BGs on the main engine, and the presenter
// scales those itself (nds_gpu2d_set_fixed_size_layers): the BGs are shown
// at k of the game rect about the centre, their native pixels magnified n
// times instead of filling the screen. That needs no 3D resolution above 1x.
//   * The message manager's 2D mode (byte mgr+0x19CC, chosen per message by
//     the open calls 0x02044F4C / 0x0204501C): 0x020439C0 renders the box
//     into BG2 (translucent background, blended 10/6 over the 3D) and BG3
//     (text) at the fixed rect (2, 116, 252, 74), and turns BG2 and BG3 on.
//     NPC talk and the post-battle results use it.
//   * The camp menu: window backgrounds on BG1 (blended over the 3D), frames
//     and text on BG2.
// In the field and in battle BG1 is on but empty, so the mask is simply
// BG1..BG3; the BGs that are off are left alone.
//
// Set once per 3D frame, at G3_SwapBuffers; the presenter latches it when
// it composes the frame. Presentation only: nothing reaches the guest.
namespace {

// BG1..BG3, and the OBJs: the menu cursors are OBJs drawn over the windows
// (the presenter takes OBJs only on frames that split a BG).
constexpr uint8_t kWindowBgs = 0x1E;
// The OBJs alone.
constexpr uint8_t kWindowObjs = 0x10;

// Whether a 2D window is up on engine A: every one turns BG2 on (the 2D
// message box uses BG2 + BG3, the camp menu BG1 + BG2), while the field
// walk and battle show only BG1, on but empty.
bool Window2dShown() {
    constexpr uint32_t kDispcntA = 0x04000000;
    constexpr uint32_t kBg2Bg3 = 0x0C00;
    return (bus_read_u32(kDispcntA) & kBg2Bg3) != 0;
}

}  // namespace

// G3_SwapBuffers entry, once per 3D frame.
NDS_TITLE_HOOK void Dq9WindowLayers() {
    dq9::SampleScreenLayout();
    dq9::SampleCameraButtons();
    // The swap ends any mark left open (a state loaded between two hooks).
    g_mark_depth = 0;
    g_ui_draw = false;
    const bool choice = g_choice_drawn;
    g_choice_drawn = false;
    const double scale = UiScale();
    const int32_t choice_scale = g_choice_scale;
    // The field walk's stick (no 2D window up, or the treasure search's
    // HUD): on a widened view it can be pressed anywhere, not only on the
    // native screen. Not while a 3D choice window is up (Yes/No in the
    // field's message window): the stick reads the touch 1:1, and the
    // choice's entries need it mapped back through the window's scale.
    const bool stick = InGame() && dq9::FieldLoaded() && !dq9::InBattle() &&
                       !choice &&
                       (!Window2dShown() || dq9::TreasureSearch());
    nds_title_set_touch_stick(stick);
    // With a 2D window up (the camp menu, a message box) a tap beyond the
    // DS screen counts as one at its nearest edge, so "tap outside the
    // window to close it" works over the whole wide view.
    nds_title_set_touch_outside(InGame() && dq9::FieldLoaded() &&
                                !dq9::InBattle() && !stick);
    if (scale >= 1.0 || !InGame()) {
        nds_gpu2d_set_fixed_size_layers(0, 1.0f, 0, 0);
        nds_title_set_unscaled_touch_rect(0, 0, 0, 0);
        nds_title_set_touch_unscaled(false);
    } else if (choice && !Window2dShown() && choice_scale < kOne) {
        // A 3D choice window with no 2D window up (Yes/No in the field's
        // message window): its cursor is an OBJ and no BG is split, so the
        // OBJs are split alone, at the 3D window's own scale (it can stop
        // shrinking before the 2D layers do). The touchscreen maps the
        // mouse back through the same scale, onto the list's entries.
        nds_gpu2d_set_fixed_size_layers(
            kWindowObjs, static_cast<float>(choice_scale) / kOne, kAnchorX,
            kAnchorY);
        nds_title_set_unscaled_touch_rect(176, 0, 256, 40);
        nds_title_set_touch_unscaled(false);
    } else {
        nds_gpu2d_set_fixed_size_layers(kWindowBgs, static_cast<float>(scale),
                                        kAnchorX, kAnchorY);
        // The touchscreen's Menu button (top right) is not part of the
        // scaled layers: it shrinks in place and maps its own touch
        // (Dq9MenuButton), so a click there must not be mapped back through
        // the layers' scale. The corner is generous; the
        // frontend only honours it where the scaled UI is not shown.
        nds_title_set_unscaled_touch_rect(176, 0, 256, 40);
        // With no 2D window up (the field walk) the whole touchscreen is
        // the walking stick, drawn and read at the DS's full size: the
        // split layers are empty, so a touch must not be pulled through
        // their scale towards the centre. The treasure search shows its
        // HUD on BG2 but still walks under the stick.
        nds_title_set_touch_unscaled(!Window2dShown() ||
                                     dq9::TreasureSearch());
    }
    // The treasure search's HUD button (Put Map Away) is drawn scaled over
    // that stick: a press on it is mapped back through the scale.
    nds_title_set_touch_ui_hit(InGame() && scale < 1.0 &&
                               dq9::TreasureSearch());
}
