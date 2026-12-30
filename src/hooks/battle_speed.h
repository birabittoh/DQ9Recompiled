// The battle speed's effect on the game's clock (battle_speed.cpp).
#pragma once

#include <cstdint>

namespace dq9 {

// How much faster than normal the battle's time runs now, in halves: 2 (1x)
// outside a battle. CPU thread only.
constexpr uint32_t kNormalBattleSpeed = 2;
uint32_t BattleSpeedHalves();

// This machine's own setting, 0 (Normal) to 3, which its guests follow, and
// the one in use: the host's while visiting another player's world.
uint32_t BattleSpeedSetting();
uint32_t BattleSpeedInUse();

// The battle's panel manager (control + 14176) while a command menu takes
// input, 0 otherwise. CPU thread only.
uint32_t BattleCommandMenu();

}  // namespace dq9
