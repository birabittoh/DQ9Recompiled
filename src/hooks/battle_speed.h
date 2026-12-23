// The battle speed's effect on the game's clock (battle_speed.cpp).
#pragma once

#include <cstdint>

namespace dq9 {

// How much faster than normal the battle's time runs now, in halves: 2 (1x)
// outside a battle. CPU thread only.
constexpr uint32_t kNormalBattleSpeed = 2;
uint32_t BattleSpeedHalves();

}  // namespace dq9
