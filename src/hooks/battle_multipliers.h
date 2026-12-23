// The battle multipliers' rules for who sets them (battle_multipliers.cpp):
// alone or hosting, this machine's own settings; visiting another player's
// world, the host's, which the Options pages show locked.
#pragma once

#include <string>

namespace dq9 {

// Multiplayer is on and this machine is a guest in another player's world
// (the game's own test, 0x0202C550).
bool VisitingAnotherWorld();

// The rows the host sets while visiting: "title.mult_...", the shared story
// (shared_story.cpp) and the battle speed (battle_speed.cpp).
inline bool IsHostSetting(const std::string& key) {
    return key.rfind("title.mult_", 0) == 0 || key == "title.shared_story" ||
           key == "title.battle_speed";
}

// The host's value of such a row (hundredths for a multiplier), for a guest.
int HostValue(const std::string& key);

// The host's battle speed setting, for a guest: 0 (Normal) from an older
// build, -1 with no message from it.
int HostBattleSpeed();

}  // namespace dq9
