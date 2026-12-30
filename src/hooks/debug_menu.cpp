// The game's own debug start menu, from Start + Select on the title.
//
// Overlay 20, the boot logos, also holds two debug screens: a page of
// version numbers, then a menu (Debug, Start, Create, Delete, Title, Chara
// Viewer, Movie) whose choice becomes the main loop's mode, the byte at
// ctx+4. It shows them when that mode is not 6, but the main loop
// (0x02000C9C) always sets 6 just before it runs the overlay. The branch
// for another mode, 0x02000F24, is still there: it runs the overlay, then
// the mode chosen.
//
// Start + Select on the title asks the frontend for a console reset, as the
// church's power-OFF screen does (quit_to_title.cpp), and the first pass of
// the main loop after it takes that branch. The next boot is a normal one.
//
// What is started from the menu saves nothing: it plays with characters of its
// own, and any save would replace the player's. That lasts until the title is
// up again (the menu's Title, a movie's end) or a reset.
#include <cstdint>
#include <cstdio>

#include "dq9_scene.h"
#include "title_hooks.h"
#include "title_save.h"

namespace {

constexpr uint32_t kMode = 0x020F33D8u + 4u;
constexpr uint8_t kTitleMode = 6;
// Any mode but 6 opens the menu, which then sets its own. Chara Viewer's is
// not one of the modes the other hooks take for the game running.
constexpr uint8_t kMenuMode = 1;

constexpr uint32_t kSelect = 4u, kStart = 8u, kR = 0x100u, kL = 0x200u;

// CPU thread.
bool g_requested = false;

// Set while the game runs from the menu. In guest memory, so a savestate made
// there still saves nothing when loaded later, and one of a normal game does:
// the last word of ITCM, in the free end quest_limit.cpp describes.
constexpr uint32_t kSessionMark = 0x01FFFFFCu;
constexpr uint32_t kSessionMagic = 0x47424544u;  // "DEBG"

}  // namespace

// Whether the game was started from the debug menu. CPU thread.
bool Dq9DebugSession() { return bus_read_u32(kSessionMark) == kSessionMagic; }

// From the pad update, every frame (Dq9MessageTopClick, mouse_menus.cpp):
// keys = the keys held this frame. With L or R it is not ours.
void Dq9DebugMenuInput(uint32_t keys) {
    static bool was_down = false;
    const bool down =
        (keys & (kSelect | kStart | kL | kR)) == (kSelect | kStart);
    const bool pressed = down && !was_down;
    was_down = down;
    // The title runs from the field's overlay in mode 6; the logos and the
    // opening movie have another overlay in its slot.
    if (bus_read_u8(kMode) != kTitleMode || !dq9::FieldLoaded()) return;
    if (Dq9DebugSession()) {
        bus_write_u32(kSessionMark, 0u);
        std::fprintf(stderr, "[dq9-debug] back on the title, saves are on\n");
    }
    if (!pressed || g_requested) return;
    g_requested = true;
    std::fprintf(stderr, "[dq9-debug] debug menu requested\n");
    nds_title_request_reset();
}

// Before `bl 0x0200FBAC` at 0x02000F18 (main loop): r7 = ctx. The mode read
// there picks the branch.
NDS_TITLE_HOOK void Dq9DebugMenu(uint32_t* ctx) {
    if (!g_requested) return;
    g_requested = false;
    std::fprintf(stderr, "[dq9-debug] opening the debug menu, saves are off\n");
    bus_write_u32(kSessionMark, kSessionMagic);
    bus_write_u8(*ctx + 4u, kMenuMode);
}

// 0x020AAD2C, a step of any save (r0 = its state block), at its entry: from the
// debug menu the save is over at once (state 4, r0 = 1, as at its end), with
// no image built and nothing written.
NDS_TITLE_HOOK bool Dq9DebugNoSave(uint32_t* r0) {
    if (!Dq9DebugSession()) return false;
    std::fprintf(stderr, "[dq9-debug] save skipped\n");
    bus_write_u8(*r0, 4u);
    *r0 = 1u;
    return true;
}
