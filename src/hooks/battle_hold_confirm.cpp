// Holding A in battle confirms the commands one after the other: Fight, then
// each party member's command and its target, as pressing A again and again
// would.
//
// The battle's menus choose on a new A only (0x02012454: held now, not on the
// previous frame), so while A stays held the pad update leaves it out for one
// frame every so often, and the next frame is a new press.
//
// The panel manager (battle_speed.h) keeps the top menu's stack of states:
// s8 +7520.. the states, +7528 the one on top. 1 is Fight / Examine / Flee /
// Misc., with its cursor at +7529 (0 = Fight; 0x0217CB5C), and 13 the party's
// commands (0x0217F00C). Only those repeat: holding A never flees, nor runs
// through the Misc. list.
#include <chrono>
#include <cstdint>

#include "battle_speed.h"
#include "title_hooks.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kKeyA = 1u;
// A press shorter than this confirms once.
constexpr auto kDelay = std::chrono::milliseconds(400);
constexpr auto kInterval = std::chrono::milliseconds(120);

bool Repeats(uint32_t manager) {
    constexpr uint32_t kStates = 7520u, kTop = 7528u, kCursor = 7529u;
    constexpr uint8_t kTopMenu = 1u, kPartyCommands = 13u, kFight = 0u;
    const uint32_t top = bus_read_u8(manager + kTop);
    if (top >= kTop - kStates) return false;
    const uint8_t state = bus_read_u8(manager + kStates + top);
    return state == kPartyCommands ||
           (state == kTopMenu && bus_read_u8(manager + kCursor) == kFight);
}

}  // namespace

// From the pad update (Dq9MessageTopClick, mouse_menus.cpp), once per frame
// on the CPU thread: held = the keys held this frame.
void Dq9BattleHoldConfirm(uint32_t* held) {
    static bool was_down = false;
    static Clock::time_point next;
    const bool down = (*held & kKeyA) != 0u;
    const bool pressed = down && !was_down;
    was_down = down;
    if (!down) return;
    const Clock::time_point now = Clock::now();
    if (pressed) {
        next = now + kDelay;
        return;
    }
    if (now < next) return;
    const uint32_t manager = dq9::BattleCommandMenu();
    if (!manager || !Repeats(manager)) return;
    *held &= ~kKeyA;
    next = now + kInterval;
}
